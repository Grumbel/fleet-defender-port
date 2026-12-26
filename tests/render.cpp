// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "flight.hpp"
#include "renderer.hpp"
#include <SDL3/SDL.h>
#define GL_GLEXT_PROTOTYPES
#include <GL/glcorearb.h>
#include <algorithm>
#include <iostream>

using namespace fd;
namespace {
void check_pixels() {
    // Layer one has a known texel and its own palette. Bias it down by two
    // indices and cover the result with a transparent masked triangle.
    std::array<Texture, 2> pages{};
    for (auto &page : pages) {
        page.height = 1;
        page.indices.resize(256);
    }
    pages[1].indices[7] = 19;
    pages[1].palette[17 * 3] = 255;
    pages[1].palette[17 * 3 + 2] = 255;
    Renderer renderer(pages);
    Scene scene;
    for (int layer : {1, 0}) {
        for (auto point : {Vec3{-1, -1, 0}, Vec3{1, -1, 0}, Vec3{0, 1, 0}})
            scene.vertices.push_back({point, {7, 0, 0}, {float(layer), -2, float(2 - layer)}});
    }
    scene.batches = {{0, 3}, {3, 3}};
    renderer.draw(scene, {.heading = 0, .elevation = 0}, 64, 64);
    std::array<std::uint8_t, 4> pixel{};
    glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
    if (pixel[0] != 255 || pixel[1] != 0 || pixel[2] != 255 || glGetError() != GL_NO_ERROR)
        throw std::runtime_error("indexed texture, bias or mask mismatch");
}
void check_composition() {
    // At 64x64, the center of the triangle lies over the model layer.
    // The top corners are scenery and the bottom strip is untouched VGA.
    std::array<Texture, 1> pages{};
    Renderer renderer(pages);
    FlightFrame frame;
    frame.serial = 1;
    frame.near_plane = 1;
    frame.background.assign(320 * 170, 2);
    frame.after.assign(320 * 170, 1);
    std::array<std::uint32_t, 256> palette{};
    palette[1] = 0xffcc0000;
    palette[2] = 0xff00cc00;
    palette[3] = 0xff0000cc;
    palette[4] = 0xffcccc00;
    frame.tint[3] = 4;

    std::array<Vec3, 3> triangle{Vec3{-2, -2, 2}, Vec3{2, -2, 2}, Vec3{0, 2, 2}};
    Command cmd{};
    cmd.op = Op::flat;
    cmd.corners = {{0}, {1}, {2}};
    frame.scene.append(cmd, triangle, 0, false, false, 0x0303);
    auto draw = [&](const FlightFrame *input) {
        std::vector<std::uint32_t> vga(320 * 200, palette[1]);
        renderer.present(input, palette, vga, 320, 200, {0, 0, 64, 64});
    };
    auto expect = [](int x, int y, std::uint32_t rgb) {
        std::uint32_t pixel = 0;
        glReadPixels(x, y, 1, 1, GL_BGRA, GL_UNSIGNED_BYTE, &pixel);
        if (pixel != rgb || glGetError() != GL_NO_ERROR)
            throw std::runtime_error("incorrect OpenGL flight composite");
    };
    draw(&frame);
    expect(32, 32, palette[3]);
    expect(1, 63, palette[2]);
    expect(32, 1, palette[1]);
    // A cached model layer must still respond to live palette updates.
    palette[3] = 0xffcc00cc;
    draw(&frame);
    expect(32, 32, palette[3]);
    ++frame.serial;
    frame.scene.append(cmd, triangle, 0, false, false, 0xfa00);
    draw(&frame);
    expect(32, 32, palette[4]);
    // Each small overlapping tint reads the preceding polygon, even
    // when several fans can otherwise be submitted in one call.
    ++frame.serial;
    frame.tint[4] = 2;
    std::array<Vec3, 3> glass{Vec3{-0.5f, -0.5f, 2}, Vec3{0.5f, -0.5f, 2}, Vec3{0, 0.5f, 2}};
    frame.scene.append(cmd, glass, 0, false, false, 0xfa00);
    frame.scene.append(cmd, glass, 0, false, false, 0xfa00);
    frame.tint[2] = 3;
    draw(&frame);
    expect(32, 32, palette[3]);
    expect(20, 32, palette[4]);
    // A small off-center canopy must sample its own backing polygon.
    // The opposite half of the screen has only the fallback background.
    // Drawing an instrument to the window first makes Mesa keep the
    // window's flipped gl_FragCoord for the next offscreen tint.
    frame.hud.strokes = {{100, 50, 120, 50, 3}};
    draw(&frame);
    ++frame.serial;
    frame.scene = {};
    for (auto &point : glass)
        point[1] += 1;
    frame.tint[1] = 4;
    frame.tint[3] = 1;
    frame.scene.append(cmd, glass, 0, false, false, 0x0101);
    frame.scene.append(cmd, glass, 0, false, false, 0xfa00);
    draw(&frame);
    expect(32, 48, palette[4]);
    expect(32, 16, palette[2]);
    frame.hud.strokes.clear();
    frame.tint[3] = 4;
    // A cloud row wraps negative U and positive V within the bottom
    // right quadrant of the live page, then translates through row 7.
    ++frame.serial;
    frame.sky_texels.resize(65536);
    frame.sky_texels[130 * 256 + 255] = 9;
    frame.sky_maps.resize(8 * 256);
    frame.sky_maps[7 * 256 + 9] = 3;
    frame.scene = {};
    // At pixel (32,32) the interpolated column is 0.5 and step is 1.
    // Multiplying at the vertices would hit a different texel.
    for (auto point : triangle)
        frame.scene.vertices.push_back(
            {point, {-1, 130.5f, 16 * point[0]}, {0, 0x8080, 3 + 7}, {32 * point[1], 0}});
    frame.scene.batches = {{0, 3}};
    draw(&frame);
    expect(32, 32, palette[3]);
    // Software draws between scenery and objects retain their coverage.
    frame.software.assign(frame.after.size(), 1);
    draw(&frame);
    expect(32, 32, palette[1]);
    frame.software.clear();
    // A canopy upright over native scenery stays opaque even when
    // the panel and software sky share the same palette index.
    Picture panel;
    panel.indices.assign(320 * 200, 1);
    frame.panel = &panel;
    frame.window.assign(frame.after.size(), 0);
    draw(&frame);
    expect(32, 32, palette[1]);
    std::ranges::fill(frame.window, 1);
    draw(&frame);
    expect(32, 32, palette[3]);
    // Live gauges can change the static panel color.
    std::ranges::fill(frame.window, 0);
    std::ranges::fill(panel.indices, 2);
    draw(&frame);
    expect(32, 32, palette[1]);
    frame.panel = nullptr;
    // Filter across both wrap seams in RGB after the row translation.
    // Three taps are black, the nearest tap is magenta.
    ++frame.serial;
    for (auto &vertex : frame.scene.vertices) {
        vertex.attributes = {0, 128, 0};
        vertex.sky_step = {};
    }
    frame.sky_texels[128 * 256 + 128] = 9;
    draw(&frame);
    expect(32, 32, 0xff330033);
    palette[3] = 0xff0000cc;
    draw(&frame);
    expect(32, 32, 0xff000033);
    // Tint uses the nearest translated index even over filtered sky.
    ++frame.serial;
    frame.scene.append(cmd, triangle, 0, false, false, 0xfa00);
    draw(&frame);
    expect(32, 32, palette[4]);
    // A later HUD draw overwrites the original model and must win.
    std::ranges::fill(frame.after, 2);
    draw(&frame);
    expect(32, 32, palette[1]);
    draw(nullptr);
    expect(1, 63, palette[1]);
}

void check_instruments() {
    std::array<Texture, 1> pages{};
    Renderer renderer(pages);
    FlightFrame frame;
    frame.serial = 1;
    frame.near_plane = 1;
    frame.height = 150;
    frame.background.assign(frame.area(), 2);
    frame.after.assign(frame.area(), 1);
    Picture panel;
    panel.indices.assign(320 * 200, 0);
    frame.panel = &panel;
    frame.window.assign(frame.area(), 1);
    frame.window[50 * 320 + 110] = 0;
    frame.hud.strokes = {{100, 50, 120, 50, 3}, {100, 51, 101, 51, 3, true}};
    frame.needles.push_back({{40, 170, 48, 178, 1}, {}});
    for (auto i : frame.needles.back().stroke.pixels())
        frame.needles.back().under.push_back({i, 2});
    std::array<std::uint32_t, 256> palette{};
    palette[1] = 0xffcc0000;
    palette[2] = 0xff00cc00;
    palette[3] = 0xff0000cc;
    auto draw = [&](bool covered) {
        std::vector<std::uint32_t> vga(320 * 200, palette[1]);
        if (covered)
            vga[170 * 320 + 40] = palette[3];
        renderer.present(&frame, palette, vga, 320, 200, {0, 0, 960, 600});
    };
    // Sample one of the nine framebuffer pixels within each VGA pixel.
    auto sample = [](int x, int y, int dx = 1, int dy = 1) {
        std::uint32_t pixel = 0;
        glReadPixels(3 * x + dx, 599 - (3 * y + dy), 1, 1, GL_BGRA, GL_UNSIGNED_BYTE, &pixel);
        return pixel;
    };
    draw(false);
    if (sample(100, 50) != palette[3] || sample(110, 50) != palette[1] ||
        sample(101, 51, 2, 2) != palette[3] || sample(102, 51) != palette[2])
        throw std::runtime_error("HUD mask or bitmap coverage");
    // The corner of the original stair step must show the dial beneath.
    if (sample(44, 174) != palette[1] || !(sample(44, 174, 0, 2) & 0x00ff00))
        throw std::runtime_error("missing needle or dial background");
    draw(true);
    if (sample(40, 170) != palette[3] || sample(44, 174, 0, 2) != palette[1] ||
        glGetError() != GL_NO_ERROR)
        throw std::runtime_error("covered needle did not retain VGA pixels");

    // Clip a tilted horizon to the instrument opening. One pixel is
    // covered by a later VGA draw and one is outside the copy mask.
    auto &display = frame.displays[Display::attitude];
    for (unsigned y = 150; y <= 190; ++y)
        for (unsigned x = 130; x <= 190; ++x)
            if (y != 150 || x == 131 || x > 133)
                display.pixels.push_back(
                    {320 * y + x, std::uint8_t(x == 131 && y == 150 ? 2 : 1), 2});
    display.faces.push_back({{{{120, 140}, {200, 140}, {200, 190}, {120, 150}}}, 3});
    // The range ring covers the horizontal line, then a contact
    // covers the left side of the ring. Skip the VGA ring sample.
    display.rings.push_back({{160, 170}, 8, 1, 1, 1});
    display.marks.strokes = {{150, 170, 170, 170, 2},
                             {160, 178, 160, 178, 1},
                             {151, 170, 153, 170, 3, true},
                             {135, 180, 145, 180, 3}};
    // A second display under the same bounding rectangle must have
    // independent clipping, even if the foreground palette matches.
    auto &radar = frame.displays[Display::radar];
    radar.pixels.push_back({150 * 320 + 132, 1, 2});
    radar.pixels.push_back({150 * 320 + 133, 1, 2});
    radar.marks.strokes.push_back({133, 150, 136, 150, 1});
    draw(false);
    if (sample(132, 150) != palette[2] || sample(133, 150) != palette[1] ||
        sample(134, 150) != palette[3])
        throw std::runtime_error("display masks overlap");
    if (sample(130, 150) != palette[1] || sample(131, 150) != palette[1] ||
        sample(140, 170) != palette[2] || sample(180, 170) != palette[3] ||
        sample(140, 180) != palette[3])
        throw std::runtime_error("attitude mask, horizon or marks");
    if (sample(168, 170) != palette[1] || sample(152, 170) != palette[3])
        throw std::runtime_error("incorrect ring and contact order");
    if (sample(160, 177) != palette[1] || sample(160, 178) != palette[2] ||
        glGetError() != GL_NO_ERROR)
        throw std::runtime_error("attitude ring aspect ratio");
}
} // namespace

int main() try {
    if (!SDL_Init(SDL_INIT_VIDEO))
        throw std::runtime_error(SDL_GetError());
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    auto window = SDL_CreateWindow("render test", 960, 600, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!window)
        throw std::runtime_error(SDL_GetError());
    auto context = SDL_GL_CreateContext(window);
    if (!context)
        throw std::runtime_error(SDL_GetError());
    check_pixels();
    check_composition();
    check_instruments();
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
