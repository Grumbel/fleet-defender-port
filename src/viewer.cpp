// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "renderer.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>

using namespace fd;
namespace {
void screenshot(const std::string &filename, int width, int height) {
    auto bytes = read_frame_png(width, height);
    std::ofstream out;
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.open(filename, std::ios::binary);
    out.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    out.close();
}

void run(SDL_Window *window, const Assets &assets, std::string name, const std::string &output) {
    Renderer renderer(assets.textures);
    View view;
    bool terrain = assets.worlds.contains(name);
    bool cockpit = assets.cockpits.contains(name);
    std::vector<std::string> names;
    int x = 0, y = 0;
    auto reset = [&] {
        view = {};
        if (terrain) {
            view.heading = 0;
            view.elevation = 0.85f;
            auto &heights = assets.worlds.at(name).elevation;
            auto peak = std::ranges::max_element(heights) - heights.begin();
            x = peak % World::side;
            y = peak / World::side;
        }
    };
    if (cockpit) {
        for (auto &[key, picture] : assets.cockpits)
            names.push_back(key);
    } else if (terrain) {
        for (auto &[key, world] : assets.worlds)
            names.push_back(key);
    } else {
        names.push_back("F14");
        for (auto &[key, model] : assets.models)
            names.push_back(key);
    }
    reset();
    for (;;) {
        int w, h;
        if (!SDL_GetWindowSizeInPixels(window, &w, &h))
            throw std::runtime_error(SDL_GetError());
        if (w > 0 && h > 0) {
            if (cockpit) {
                auto &picture = assets.cockpits.at(name);
                std::vector<std::uint32_t> pixels;
                pixels.reserve(picture.indices.size());
                for (auto index : picture.indices)
                    pixels.push_back(picture.palette[index]);
                int unit = std::min(w / 4, h / 3);
                renderer.present(nullptr, picture.palette, pixels, Picture::width, Picture::height,
                                 {(w - 4 * unit) / 2, (h - 3 * unit) / 2, 4 * unit, 3 * unit});
            } else {
                auto scene = terrain ? survey(assets.worlds.at(name), x, y, view.textured)
                                     : make_scene(assets, name, view);
                renderer.draw(scene, view, w, h);
            }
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
        if (terrain)
            title = name + " (" + std::to_string(x) + ", " + std::to_string(y) +
                    ") | WASD move, arrows change world, drag to orbit, wheel to zoom";
        if (cockpit)
            title = name + " | arrows change picture, Esc exits";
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
                if (terrain) {
                    int dx = (event.key.key == SDLK_D) - (event.key.key == SDLK_A);
                    int dy = (event.key.key == SDLK_S) - (event.key.key == SDLK_W);
                    x = std::uint8_t(x + dx);
                    y = std::uint8_t(y + dy);
                    if (dx || dy)
                        continue;
                }
                switch (event.key.key) {
                case SDLK_F:
                    view.wireframe = !view.wireframe;
                    break;
                case SDLK_ESCAPE:
                    return;
                case SDLK_LEFT:
                    name = names[(selected + names.size() - 1) % names.size()];
                    if (terrain)
                        reset();
                    break;
                case SDLK_RIGHT:
                    name = names[(selected + 1) % names.size()];
                    if (terrain)
                        reset();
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
                    reset();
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
    std::string kind = "--model";
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help") {
            std::cout << "Usage: fleet-defender-viewer [--model NAME | --world NAME | --cockpit "
                         "NAME] [--screenshot "
                         "FILE] [--list "
                         "| --check] [GAME_DIR]\n";
            return 0;
        } else if (arg == "--list")
            list = true;
        else if (arg == "--check")
            check = true;
        else if ((arg == "--model" || arg == "--world" || arg == "--cockpit") && i + 1 < argc) {
            kind = arg;
            name = argv[++i];
        } else if (arg == "--screenshot" && i + 1 < argc)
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
        for (auto &[key, picture] : assets.cockpits)
            std::cout << key << '\n';
        for (auto &[key, world] : assets.worlds)
            std::cout << key << '\n';
        return 0;
    }
    if (check) {
        assets.describe();
        for (auto &[key, m] : assets.models)
            make_scene(assets, key, {});
        make_scene(assets, "F14", {.sweep = 48});
        for (auto &[key, world] : assets.worlds)
            survey(world, 128, 128, true);
        return 0;
    }
    for (char &c : name)
        c = char(std::toupper(static_cast<unsigned char>(c)));
    if (kind == "--cockpit") {
        if (!name.ends_with(".PIC"))
            name += ".PIC";
        if (!assets.cockpits.contains(name))
            throw std::runtime_error("unknown cockpit picture " + name);
    } else if (kind == "--world") {
        if (!name.ends_with(".WLD"))
            name += ".WLD";
        if (!assets.worlds.contains(name))
            throw std::runtime_error("unknown world " + name);
    } else if (name != "F14") {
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
