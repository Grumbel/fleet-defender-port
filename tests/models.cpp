// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "cockpit.hpp"
#include "model.hpp"
#include "world.hpp"
#include <iostream>
#include <stdexcept>

using namespace fd;
namespace {
void require(bool ok, const char *why) {
    if (!ok)
        throw std::runtime_error(why);
}

void reject(auto decode, std::span<const std::uint8_t> data) {
    try {
        decode(data);
    } catch (const std::runtime_error &) {
        return;
    }
    throw std::runtime_error("accepted a malformed asset");
}

void model_test() {
    // One two-sided plane, three vertices and a gated textured triangle.
    std::vector<std::uint8_t> data(16);
    data.insert(data.end(), {1,   0,   3,  0,  1, 0, // counts
                             0,   0,   0,  0,  0, 64, 0,    0,   0,   0, 0,    128, 0,  0, 255, 255,
                             255, 255, 0,  0,  0, 0,  0,    0,   0,   0, 1,    0,   0,  0, 0,   0,
                             1,   0,   0,  0,  0, 0,  0x40, 2,   64,  0, 0x82, 1,   5,  3, 0,   10,
                             20,  1,   30, 40, 2, 50, 60,   254, 123, 0, 1,    44,  255});
    auto m = decode_3dz(data);
    require(m.vertices[0].position[0] == -1 && m.vertices[2].displacement == 36, "vertex fields");
    auto &commands = m.nodes[0].commands;
    State state{};
    require(commands.size() == 2 && !commands[0].enabled(state) && commands[1].enabled(state),
            "condition should affect only the next command");
    state[2] = 257;
    require(commands[0].enabled(state) && commands[0].corners[1].v == 40 &&
                commands[0].bias == -2 && commands[0].color == 123,
            "texture fields");
    for (std::size_t i = 0; i < data.size(); ++i)
        reject(decode_3dz, std::span(data).first(i));
    for (auto offset : {36, 62, 68, 79}) {
        auto bad = data;
        bad.at(offset) = offset == 36 ? 0 : 254;
        reject(decode_3dz, bad);
    }

    m.nodes.resize(3, m.nodes[0]);
    m.nodes[0].child = {1, 2};
    m.nodes[0].two_sided = false;
    using Order = std::vector<std::uint8_t>;
    std::array<Coord, 1> eye{{{0, 0, -1}}};
    require(m.draw_order(eye) == Order{1, 2}, "backface order");
    m.nodes[0].constant = 16384;
    require(m.draw_order(eye) == Order{2, 0, 1}, "on-plane order");
    require(m.draw_order(eye, 2) == Order{1, 2}, "scaled plane distance");
}

void cockpit_test() {
    // One padded DAC entry and a stream crossing both code width
    // transitions and the implicit dictionary reset at code 1792.
    std::vector<std::uint8_t> data{'M', '0', 6, 0, 7,  7, 63,  0, 0, 255,
                                   'X', '0', 0, 0, 64, 1, 200, 0, 11};
    unsigned pending = 0, bits = 0, position = 0;
    auto put = [&](unsigned code) {
        pending |= code << bits;
        bits += position < 256 ? 9 : position < 768 ? 10 : 11;
        position = (position + 1) % 1792;
        while (bits >= 8) {
            data.push_back(pending);
            pending >>= 8;
            bits -= 8;
        }
    };
    for (unsigned code : {7, 257, 0x90, 255, 0x90, 0})
        put(code); // three 7s, another 254 copies and a literal 0x90
    for (unsigned i = 0; i < 2048; ++i)
        put(i % 100);
    for (unsigned n = 64000 - 258 - 2048; n;) {
        unsigned length = std::min(255u, n);
        put(8);
        put(0x90);
        put(length);
        n -= length;
    }
    if (bits)
        data.push_back(pending);
    data[12] = data.size() - 14;
    data[13] = (data.size() - 14) >> 8;
    auto pic = decode_cockpit(data);
    require(pic.palette[7] == 0xffff0000 && pic.indices.size() == 64000 && pic.indices[256] == 7 &&
                pic.indices[257] == 0x90 && pic.indices[258 + 2047] == 47 &&
                pic.indices.back() == 8,
            "PIC dictionary, runs or palette");
    reject(decode_cockpit, std::span(data).first(data.size() - 1));
    for (unsigned offset : {6, 14, 18, 19}) {
        auto bad = data;
        bad.at(offset) = offset == 19 ? 0x90 : 255;
        reject(decode_cockpit, bad);
    }
    data[20] |= 1; // first code exceeds the empty dictionary
    reject(decode_cockpit, data);
}

void mask_test() {
    // Two spans in the first row, one in the next, then an empty
    // row. The second row extends below the active flight viewport.
    std::vector<std::uint8_t> data{2, 0, 0, 0,   8, 0, 3, 0,   1, 0, 3, 0,
                                   2, 0, 2, 128, 0, 0, 8, 128, 8, 0, 0, 128};
    std::array<std::uint8_t, Picture::width> row{};
    auto apply = [&](auto bytes) { apply_mask(bytes, row, true); };
    apply(data);
    require(!row[2] && row[3] && row[5] && !row[6] && !row[7] && row[8] && row[9] && !row[10],
            "incorrect cockpit spans");
    apply_mask(data, row, false);
    require(!row[3] && !row[9], "instrument did not cover window");
    reject(apply, std::span(data).first(15));
    data[10] = 9;
    reject(apply, data);
    data[1] = 2;
    reject(apply, data);
}

void world_test() {
    std::vector<std::uint8_t> data(862992);
    data[2] = 63;
    data[768 + 255] = 17;
    data[768 + 65536 + 256] = 79;
    data[768 + 65536] = 255;
    data[768 + 12 * 65536] = 42;
    std::vector<Texture> pages(1);
    auto decode = [&](auto bytes) { return decode_world(bytes, pages); };
    auto world = decode(data);
    require(world.height(-1, 256) == 136 && world.tile(256, 1) == 79 && world.tile(0, 0) == 255,
            "WLD map layout and wrap");
    require(world.first_page == 1 && pages.size() == 11 && pages.back().indices[0] == 42 &&
                pages.front().indices.empty() && pages[1].palette[2] == 255,
            "WLD atlas offsets and DAC conversion");
    reject(decode, std::span(data).first(data.size() - 1));
    data[768 + 65536] = 80;
    reject(decode, data);
    data[768 + 65536] = 0;
    data[0] = 64;
    reject(decode, data);
    require(pages.size() == 11, "malformed world added texture pages");
}

void texture_test() {
    std::vector<std::uint8_t> data(128);
    data[0] = 10;
    data[1] = 5;
    data[2] = 1;
    data[3] = 8;
    data[8] = 255;
    data[65] = 1;
    data[67] = 1;
    data.insert(data.end(), {0xff, 5, 0xff, 5, 0xff, 5, 0xff, 5, 1, 2, 0xc2, 200, 12});
    data.resize(data.size() + 768);
    data.back() = 250;
    auto page = decode_pcx(data);
    require(page.indices.size() == 256 && page.indices[251] == 5 && page.indices[253] == 2 &&
                page.indices[255] == 200 && page.palette.back() == 250,
            "RLE and palette");
    data[138] = 0xc3;
    reject(decode_pcx, data);
    data[138] = 0xc0;
    reject(decode_pcx, data);
}
} // namespace
int main() try {
    model_test();
    texture_test();
    world_test();
    cockpit_test();
    mask_test();
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
