// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "scene.hpp"

namespace fd {
std::vector<std::uint8_t> read_frame_png(int width, int height);
struct FlightFrame;
struct Viewport {
    int x, y, width, height;
};
// Create and destroy while the same OpenGL 3.3 core context is current.
class Renderer {
    unsigned program, vao, buffer, textures[6], target;
    int target_width = 0, target_height = 0;
    int palette_row;
    unsigned rendered = 0;
    std::array<std::uint32_t, 256> sky_palette{};
    void submit(const Scene &scene, const View &view, const Viewport &viewport, float near_plane);

  public:
    explicit Renderer(std::span<const Texture> pages);
    ~Renderer();
    Renderer(const Renderer &) = delete;
    Renderer &operator=(const Renderer &) = delete;
    void present(const FlightFrame *frame, std::span<const std::uint32_t, 256> palette,
                 std::span<std::uint32_t> pixels, int width, int height, const Viewport &viewport);
    void draw(const Scene &scene, const View &view, int width, int height);
};
} // namespace fd
