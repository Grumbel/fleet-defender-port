// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "renderer.hpp"
#include <SDL3/SDL.h>
#define GL_GLEXT_PROTOTYPES
#include <GL/glcorearb.h>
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
} // namespace

int main() try {
    if (!SDL_Init(SDL_INIT_VIDEO))
        throw std::runtime_error(SDL_GetError());
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    auto window = SDL_CreateWindow("render test", 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!window)
        throw std::runtime_error(SDL_GetError());
    auto context = SDL_GL_CreateContext(window);
    if (!context)
        throw std::runtime_error(SDL_GetError());
    check_pixels();
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
