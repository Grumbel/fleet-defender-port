// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "hud.hpp"
#include <iostream>
#include <stdexcept>

using namespace fd;
namespace {
void rejects(auto draw) {
    try {
        draw();
    } catch (const std::runtime_error &) {
        return;
    }
    throw std::runtime_error("invalid HUD input accepted");
}

void check_lines() {
    // Both halves of a shallow slope hit a tie. Reversing the
    // endpoints must leave the driver walking down the same rows.
    std::vector<unsigned> shallow{0, 321, 322, 643, 644};
    std::vector<unsigned> steep{2, 321, 641, 960, 1280};
    if (Stroke{0, 0, 4, 2, 1}.pixels() != shallow || Stroke{4, 2, 0, 0, 1}.pixels() != shallow ||
        Stroke{2, 0, 0, 4, 1}.pixels() != steep ||
        Stroke{319, 199, 319, 199, 1}.pixels() != std::vector<unsigned>{63999})
        throw std::runtime_error("wrong VGA line coverage");
    rejects([] { Stroke{0, 0, 320, 0, 1}.pixels(); });
}

void check_bitmaps() {
    Hud hud;
    Hud::Port port{10, 1, 7, 2};
    std::vector<std::uint8_t> fonts{1, 0, 14, 0, 2, 1,    'A',  'B',  1,
                                    0, 2, 1,  0, 0, 0xc0, 0x80, 0x80, 0x80};
    const std::uint8_t label[]{'A', 0x86, 'B', 0xff, 'A', 0};
    hud.text(port, 0, 0, 4, label, fonts, 1);
    fonts[9] = 3; // Fixed advance, clipped left and bottom edges.
    hud.text(port, -1, 2, 5, label, fonts, 1);
    const std::uint8_t sprite[]{4, 0, 1, 0, 3, 0, 1, 0, 7, 0, 7};
    hud.sprite(port, 3, 0, sprite);
    std::vector<std::uint8_t> image(320 * 4);
    hud.rasterize(image);
    std::vector<std::uint8_t> expected(image.size());
    for (auto i : {0, 1, 5, 320, 325})
        expected[330 + i] = 4;
    expected[333] = expected[653] = expected[973] = 6;
    expected[334] = expected[336] = 7;
    expected[970] = expected[977] = 5;
    if (image != expected || hud.glyphs != 6 || hud.sprites != 1)
        throw std::runtime_error("incorrect HUD text, color or clipping");
    rejects([&] { hud.sprite(port, 0, 0, std::span(sprite).first(10)); });
    rejects([&] { hud.text(port, 0, 0, 4, label, fonts, 2); });
    fonts.pop_back();
    rejects([&] { hud.text(port, 0, 0, 4, label, fonts, 1); });
}
} // namespace

int main() try {
    check_lines();
    check_bitmaps();
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
