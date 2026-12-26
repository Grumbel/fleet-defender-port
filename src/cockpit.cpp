// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "cockpit.hpp"
#include <algorithm>
#include <stdexcept>

namespace fd {
namespace {
using Bytes = std::span<const std::uint8_t>;
void require(bool ok, const char *why) {
    if (!ok)
        throw std::runtime_error(why);
}

unsigned word(Bytes bytes, unsigned pos) { return bytes[pos] | (bytes[pos + 1] << 8); }

Bytes chunk(Bytes &bytes, char type) {
    require(bytes.size() >= 4 && bytes[0] == type && bytes[1] == '0', "missing PIC chunk");
    unsigned size = word(bytes, 2);
    require(size <= bytes.size() - 4, "truncated PIC chunk");
    auto data = bytes.subspan(4, size);
    bytes = bytes.subspan(4 + size);
    return data;
}

// X0 packs 9..11 bit LZW codes least significant bit first. Code
// 256 is reserved. The dictionary restarts implicitly when full.
std::vector<std::uint8_t> unpack(Bytes input) {
    constexpr unsigned capacity = 1 << 11, first = 257;
    constexpr unsigned size = Picture::width * Picture::height;
    std::array<unsigned, capacity> prefix;
    std::array<std::uint8_t, capacity> suffix, stack;
    std::vector<std::uint8_t> pixels;
    pixels.reserve(size);
    bool repeat = false;
    auto emit = [&](std::uint8_t c) {
        if (!repeat && c == 0x90) {
            repeat = true;
            return;
        }
        unsigned count = 1;
        if (repeat) {
            repeat = false;
            if (c == 0)
                c = 0x90;
            else {
                require(!pixels.empty(), "PIC run without a pixel");
                count = c - 1;
                c = pixels.back();
            }
        }
        require(count <= size - pixels.size(), "PIC run exceeds image");
        pixels.insert(pixels.end(), count, c);
    };

    unsigned bits = 9, next = first, previous = 256, head = 0;
    unsigned packed = 0, available = 0;
    for (auto byte : input) {
        packed |= unsigned(byte) << available;
        available += 8;
        if (available < bits)
            continue;
        unsigned code = packed & ((1u << bits) - 1);
        available -= bits;
        packed >>= bits;
        require(code != 256 && code <= next, "invalid PIC dictionary reference");
        unsigned cursor = code, depth = 0;
        if (code == next) {
            require(previous != 256, "invalid initial PIC code");
            stack[depth++] = head;
            cursor = previous;
        }
        while (cursor >= first) {
            stack[depth++] = suffix[cursor];
            cursor = prefix[cursor];
        }
        head = cursor;
        emit(head);
        while (depth)
            emit(stack[--depth]);
        if (previous != 256) {
            prefix[next] = previous;
            suffix[next++] = head;
        }
        previous = code;
        if (next == capacity) {
            previous = 256;
            next = first;
            bits = 9;
        } else if (next == (1u << bits))
            ++bits;
    }
    require(!repeat && pixels.size() == size && available < 8 && packed == 0, "invalid PIC end");
    return pixels;
}
} // namespace

Picture decode_cockpit(Bytes bytes) {
    Picture picture;
    auto colors = chunk(bytes, 'M');
    require(colors.size() >= 2 && colors[0] <= colors[1] &&
                colors.size() == ((3u + 3u * (colors[1] - colors[0] + 1u)) & ~1u),
            "invalid PIC palette range");
    picture.palette.fill(0xff000000);
    unsigned offset = 2;
    for (unsigned i = colors[0]; i <= colors[1]; ++i) {
        for (unsigned shift : {16, 8, 0}) {
            unsigned c = colors[offset++];
            require(c <= 63, "invalid PIC DAC component");
            picture.palette[i] |= ((c << 2) | (c >> 4)) << shift;
        }
    }
    auto image = chunk(bytes, 'X');
    require(bytes.empty() && image.size() >= 5 && word(image, 0) == Picture::width &&
                word(image, 2) == Picture::height && image[4] == 11,
            "unsupported cockpit PIC layout");
    picture.indices = unpack(image.subspan(5));
    return picture;
}

void apply_mask(Bytes bytes, std::span<std::uint8_t> window, bool outside) {
    require(bytes.size() >= 8, "truncated cockpit mask");
    unsigned x = word(bytes, 0), y = word(bytes, 2), width = word(bytes, 4),
             height = word(bytes, 6);
    require(x + width <= Picture::width && y + height <= Picture::height, "invalid cockpit mask");
    if (!width || !height)
        return;
    bytes = bytes.subspan(8);
    for (unsigned row = 0; row < height; ++row) {
        unsigned column = x;
        for (;;) {
            require(bytes.size() >= 4, "truncated cockpit run");
            column += word(bytes, 0);
            unsigned packed = word(bytes, 2), count = packed & 0x7fff;
            bytes = bytes.subspan(4);
            require(column + count <= x + width, "cockpit run exceeds row");
            unsigned start = (y + row) * Picture::width + column;
            if (start + count <= window.size())
                std::fill_n(window.begin() + start, count, outside);
            column += count;
            if (!count || (packed & 0x8000))
                break;
        }
    }
}
} // namespace fd
