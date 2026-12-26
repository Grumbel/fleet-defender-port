// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace fd {
using Coord = std::array<std::int16_t, 3>;
using State = std::array<std::int16_t, 256>;

struct Joint {
    std::uint8_t axis, slot;
    Coord origin;
};

struct Vertex {
    Coord position;
    std::uint8_t group;
    std::uint16_t displacement; // first of three state words, zero for static vertices
};

struct Corner {
    std::uint8_t vertex, color = 0, u = 0, v = 0;
};

enum class Op { point, line, attachment, flat, shaded, textured, masked };

struct Command {
    Op op;
    int slot = -1;
    std::uint8_t expected = 0, attachment = 0, color = 0;
    std::int8_t bias = 0;
    std::vector<Corner> corners;

    bool enabled(const State &state) const {
        return slot < 0 || std::uint8_t(state[slot]) == expected;
    }
};

struct Node {
    Coord normal;
    std::int32_t constant;
    unsigned group;
    bool two_sided;
    std::array<std::uint8_t, 2> child;
    std::vector<Command> commands;
};

struct Model {
    unsigned radius, root;
    std::string texture;
    std::vector<Joint> joints; // group zero is implicit
    std::vector<Vertex> vertices;
    std::vector<Node> nodes;

    // One local viewpoint per group, starting with the model itself.
    std::vector<std::uint8_t> draw_order(std::span<const Coord> eyes, unsigned scale = 1) const;
};

struct Texture {
    unsigned height;
    std::vector<std::uint8_t> indices; // 256 texels per row
    std::array<std::uint8_t, 768> palette;
};

Model decode_3dz(std::span<const std::uint8_t> data);
Texture decode_pcx(std::span<const std::uint8_t> data);
} // namespace fd
