// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace fd {
struct Picture {
    static constexpr unsigned width = 320, height = 200;
    std::array<std::uint32_t, 256> palette;
    std::vector<std::uint8_t> indices;
};

Picture decode_cockpit(std::span<const std::uint8_t> bytes);
void apply_mask(std::span<const std::uint8_t> bytes, std::span<std::uint8_t> window, bool outside);
} // namespace fd
