// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "png.hpp"
#include "renderer.hpp"
#include <SDL3/SDL.h>
#define GL_GLEXT_PROTOTYPES
#include <GL/glcorearb.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>

using namespace fd;
namespace {
void screenshot(const std::string &filename, int width, int height) {
    std::vector<std::uint32_t> pixels(width * height);
    glReadPixels(0, 0, width, height, GL_BGRA, GL_UNSIGNED_BYTE, pixels.data());
    if (glGetError() != GL_NO_ERROR)
        throw std::runtime_error("OpenGL screenshot readback failed");
    for (int y = 0; y < height / 2; ++y)
        std::swap_ranges(pixels.begin() + y * width, pixels.begin() + (y + 1) * width,
                         pixels.begin() + (height - 1 - y) * width);
    auto bytes = encode_png(width, height, pixels);
    std::ofstream out;
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.open(filename, std::ios::binary);
    out.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    out.close();
}

void run(SDL_Window *window, const Assets &assets, std::string name, const std::string &output) {
    Renderer renderer(assets.textures);
    View view;
    std::vector<std::string> names{"F14"};
    for (auto &[key, model] : assets.models)
        names.push_back(key);
    for (;;) {
        int w, h;
        if (!SDL_GetWindowSizeInPixels(window, &w, &h))
            throw std::runtime_error(SDL_GetError());
        if (w > 0 && h > 0) {
            renderer.draw(make_scene(assets, name, view), view, w, h);
            if (!output.empty()) {
                screenshot(output, w, h);
                return;
            }
            if (!SDL_GL_SwapWindow(window))
                throw std::runtime_error(SDL_GetError());
        }
        std::string title =
            "Fleet Defender | " + name +
            " | drag to orbit, wheel to zoom, arrows to browse, T texture, W wireframe";
        SDL_SetWindowTitle(window, title.c_str());
        SDL_Event event;
        if (!SDL_WaitEvent(&event))
            throw std::runtime_error(SDL_GetError());
        do {
            if (event.type == SDL_EVENT_QUIT)
                return;
            if (event.type == SDL_EVENT_MOUSE_MOTION && (event.motion.state & SDL_BUTTON_LMASK)) {
                view.heading -= 0.008f * event.motion.xrel;
                view.elevation =
                    std::clamp(view.elevation + 0.008f * event.motion.yrel, -1.56f, 1.56f);
            }
            if (event.type == SDL_EVENT_MOUSE_WHEEL)
                view.zoom = std::clamp(view.zoom * std::pow(1.12f, event.wheel.y), 0.05f, 40.f);
            if (event.type == SDL_EVENT_KEY_DOWN) {
                auto selected = std::ranges::find(names, name) - names.begin();
                switch (event.key.key) {
                case SDLK_ESCAPE:
                    return;
                case SDLK_LEFT:
                    name = names[(selected + names.size() - 1) % names.size()];
                    break;
                case SDLK_RIGHT:
                    name = names[(selected + 1) % names.size()];
                    break;
                case SDLK_T:
                    view.textured = !view.textured;
                    break;
                case SDLK_W:
                    view.wireframe = !view.wireframe;
                    break;
                case SDLK_SPACE:
                    view.sweep = view.sweep == 0 ? 48 : 0;
                    break;
                case SDLK_R:
                    view = {};
                    break;
                }
            }
        } while (SDL_PollEvent(&event));
    }
}
} // namespace

int main(int argc, char **argv) try {
    std::filesystem::path game;
    std::string name = "F14", output;
    bool list = false, check = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help") {
            std::cout << "Usage: fleet-defender-viewer [--model NAME] [--screenshot FILE] [--list "
                         "| --check] [GAME_DIR]\n";
            return 0;
        } else if (arg == "--list")
            list = true;
        else if (arg == "--check")
            check = true;
        else if (arg == "--model" && i + 1 < argc)
            name = argv[++i];
        else if (arg == "--screenshot" && i + 1 < argc)
            output = argv[++i];
        else if (arg.starts_with("-") || !game.empty())
            throw std::runtime_error("unexpected argument " + arg);
        else
            game = arg;
    }
    if (game.empty()) {
        auto home = std::getenv("HOME");
        if (!home)
            throw std::runtime_error("specify the Steam game directory");
        game = std::filesystem::path(home) / "games/SteamLibrary/steamapps/common/Fleet Defender";
    }
    Drive drive(game / "F14GOLD", {}, game / "CD");
    Assets assets(drive);
    if (list) {
        std::cout << "model\tvertices\tnodes\tjoints\ttexture\n";
        for (auto &[key, m] : assets.models)
            std::cout << key << '\t' << m.vertices.size() << '\t' << m.nodes.size() << '\t'
                      << m.joints.size() << '\t' << m.texture << '\n';
        return 0;
    }
    if (check) {
        assets.describe();
        for (auto &[key, m] : assets.models)
            make_scene(assets, key, {});
        make_scene(assets, "F14", {.sweep = 48});
        return 0;
    }
    for (char &c : name)
        c = char(std::toupper(static_cast<unsigned char>(c)));
    if (name != "F14") {
        if (!name.ends_with(".3DZ"))
            name += ".3DZ";
        if (!assets.models.contains(name))
            throw std::runtime_error("unknown model " + name);
    }
    if (!SDL_Init(SDL_INIT_VIDEO))
        throw std::runtime_error(SDL_GetError());
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    auto window = SDL_CreateWindow("Fleet Defender", 1024, 768,
                                   SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE |
                                       (output.empty() ? 0 : SDL_WINDOW_HIDDEN));
    if (!window)
        throw std::runtime_error(SDL_GetError());
    auto context = SDL_GL_CreateContext(window);
    if (!context)
        throw std::runtime_error(SDL_GetError());
    run(window, assets, name, output);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
} catch (const std::exception &error) {
    std::cerr << "fleet-defender-viewer: " << error.what() << '\n';
    return 1;
}
