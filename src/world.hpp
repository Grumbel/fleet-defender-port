// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "model.hpp"

namespace fd {
struct World {
    static constexpr unsigned side = 256, bank_size = side * side;
    static constexpr unsigned atlas_count = 10;
    std::vector<std::uint8_t> elevation, tiles;
    unsigned first_page;
    unsigned index(int x, int y) const { return std::uint8_t(y) * side + std::uint8_t(x); }
    int height(int x, int y) const { return elevation[index(x, y)] * 8; }
    std::uint8_t tile(int x, int y) const { return tiles[index(x, y)]; }
};

World decode_world(std::span<const std::uint8_t> bytes, std::vector<Texture> &pages);
} // namespace fd
