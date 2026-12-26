// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "scene.hpp"

namespace fd {
// Create and destroy while the same OpenGL 3.3 core context is current.
class Renderer {
    unsigned program, vao, buffer, textures[2];

  public:
    explicit Renderer(std::span<const Texture> pages);
    ~Renderer();
    Renderer(const Renderer &) = delete;
    Renderer &operator=(const Renderer &) = delete;
    void draw(const Scene &scene, const View &view, int width, int height);
};
} // namespace fd
