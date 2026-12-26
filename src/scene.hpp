// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "cockpit.hpp"
#include "drive.hpp"
#include "model.hpp"
#include "world.hpp"
#include <map>
#include <optional>

namespace fd {
struct Assets {
    // EMS handles are assigned in load order. Keep the original bytes so
    // an observed model can be resolved without guessing from its handle.
    static constexpr unsigned header_size = 22;
    struct Image {
        std::string name;
        std::vector<std::uint8_t> bytes;
    };
    std::multimap<std::array<std::uint8_t, header_size>, Image> images;
    std::map<std::string, Model> models;
    std::map<std::string, unsigned> pages;
    std::vector<Texture> textures;
    unsigned cloud_page;
    std::map<std::string, World> worlds;
    std::map<std::string, Picture> cockpits;
    explicit Assets(const Drive &drive);
    void describe() const;
};

using Vec3 = std::array<float, 3>;
struct DrawVertex {
    Vec3 position;
    Vec3 attributes; // texel u, v and palette index, or sky center UV and column offset
    Vec3 material;   // page, bias or second color, and shading mode
    std::array<float, 2> sky_step{}; // UV change per scratch column
};
struct Batch {
    unsigned first, count;
    bool tint = false;
};
struct Scene {
    std::vector<DrawVertex> vertices;
    std::vector<Batch> batches;
    void append(const Command &cmd, std::span<const Vec3> positions, unsigned page, bool textured,
                bool masked = true, std::optional<std::uint16_t> colors = {});
};
struct View {
    float heading = -2.35f, elevation = 0.46f, zoom = 1, sweep = 0;
    bool textured = true, wireframe = false;
    std::array<Vec3, 3> basis() const;
};
Scene survey(const World &world, int x, int y, bool textured);
Scene make_scene(const Assets &assets, const std::string &name, const View &view);
} // namespace fd
