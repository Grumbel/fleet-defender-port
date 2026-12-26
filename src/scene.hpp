// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "drive.hpp"
#include "model.hpp"
#include <map>

namespace fd {
struct Assets {
    std::map<std::string, Model> models;
    std::map<std::string, unsigned> pages;
    std::vector<Texture> textures;
    explicit Assets(const Drive &drive);
    void describe() const;
};

using Vec3 = std::array<float, 3>;
struct DrawVertex {
    Vec3 position;
    Vec3 attributes; // texel u, v and palette index
    Vec3 material;   // page, bias and texture mode (0 solid, 1 opaque, 2 masked)
};
struct Batch {
    unsigned first, count;
};
struct Scene {
    std::vector<DrawVertex> vertices;
    std::vector<Batch> batches;
};
struct View {
    float heading = -2.35f, elevation = 0.46f, zoom = 1, sweep = 0;
    bool textured = true, wireframe = false;
    std::array<Vec3, 3> basis() const;
};
Scene make_scene(const Assets &assets, const std::string &name, const View &view);
} // namespace fd
