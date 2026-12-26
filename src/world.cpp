// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "world.hpp"
#include <algorithm>
#include <stdexcept>

namespace fd {
World decode_world(std::span<const std::uint8_t> bytes, std::vector<Texture> &pages) {
    if (bytes.size() != 862992)
        throw std::runtime_error("unexpected WLD size");
    std::array<std::uint8_t, 768> palette;
    for (unsigned i = 0; i < palette.size(); ++i) {
        auto value = bytes[i];
        if (value > 63)
            throw std::runtime_error("invalid WLD VGA component");
        palette[i] = (value << 2) | (value >> 4);
    }
    auto bank = [&](unsigned i) {
        auto data = bytes.subspan(768 + World::bank_size * i, World::bank_size);
        return std::vector<std::uint8_t>(data.begin(), data.end());
    };
    World world{bank(0), bank(1), unsigned(pages.size())};
    if (std::ranges::any_of(world.tiles, [](auto id) { return id != 255 && id >= 80; }))
        throw std::runtime_error("unknown WLD base tile");
    for (unsigned i = 0; i < World::atlas_count; ++i)
        pages.push_back({256, bank(3 + i), palette});
    return world;
}
} // namespace fd
