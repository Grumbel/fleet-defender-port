// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "hud.hpp"
#include <algorithm>
#include <cstdlib>
#include <stdexcept>

namespace fd {
namespace {
void visit_pixels(const Stroke &stroke, auto emit) {
    auto [x0, y0, x1, y1, color, bitmap] = stroke;
    auto valid = [](int x, int y) { return x >= 0 && x < 320 && y >= 0 && y < 200; };
    if (!valid(x0, y0) || !valid(x1, y1))
        throw std::runtime_error("stroke outside the VGA page");
    // The guest always walks down the screen, including tie cases.
    int start = y0 <= y1 ? y0 * 320 + x0 : y1 * 320 + x1;
    int dx = y0 <= y1 ? x1 - x0 : x0 - x1;
    int major = std::abs(dx), minor = std::abs(y1 - y0);
    int step = dx < 0 ? -1 : 1, extra = 320;
    if (major < minor) {
        std::swap(major, minor);
        std::swap(step, extra);
    }
    int error = -(major + 1) / 2;
    for (int i = 0; i <= major; ++i) {
        emit(unsigned(start));
        start += step;
        error += minor;
        if (error >= 0) {
            start += extra;
            error -= major;
        }
    }
}
} // namespace

void Hud::rasterize(std::span<std::uint8_t> image) const {
    for (auto &stroke : strokes)
        visit_pixels(stroke, [&](unsigned i) {
            if (i >= image.size())
                throw std::runtime_error("HUD outside the flight view");
            image[i] = stroke.color;
        });
}

std::vector<unsigned> Stroke::pixels() const {
    std::vector<unsigned> result;
    visit_pixels(*this, [&](unsigned i) { result.push_back(i); });
    return result;
}

void Hud::dot(Port port, int x, int y, std::uint8_t color) {
    if (x < 0 || y < 0 || x > port.right || y > port.bottom)
        return;
    x += port.x;
    y += port.y;
    if (!strokes.empty()) {
        auto &last = strokes.back();
        if (last.bitmap && last.y1 == y && last.x1 + 1 == x && last.color == color) {
            last.x1 = x;
            return;
        }
    }
    strokes.push_back({x, y, x, y, color, true});
}

void Hud::text(Port port, int x, int y, std::uint8_t color, std::span<const std::uint8_t> string,
               std::span<const std::uint8_t> fonts, unsigned id) {
    // Font directory offsets point to the first bitmap byte. The
    // metrics and optional proportional widths immediately precede it.
    auto word = [&](unsigned i) { return unsigned(fonts[i] | (fonts[i + 1] << 8)); };
    if (!id || id >= fonts.size() / 2 || id > word(0))
        throw std::runtime_error("invalid HUD font number");
    unsigned start = word(2 * id);
    if (start < 8 || start > fonts.size())
        throw std::runtime_error("invalid HUD font offset");
    auto header = fonts.subspan(start - 8, 8);
    int first = header[0], last = header[1], height = header[4];
    unsigned stride = last - first + 1;
    if (first > last || header[2] != 1 || start + stride * height > fonts.size() ||
        (!header[3] && start < 8 + stride))
        throw std::runtime_error("unsupported HUD font layout");
    auto ink = color;
    for (auto ch : string) {
        if (!ch)
            return;
        if (ch >= 128) {
            ink = ch == 255 ? color : ch & 127;
            continue;
        }
        if (ch < first || ch > last)
            continue;
        unsigned column = ch - first;
        int width = header[3] ? header[3] : fonts[start - 8 - stride + column];
        if (width > 8)
            throw std::runtime_error("invalid HUD glyph width");
        for (int j = 0; j < height; ++j)
            for (int i = 0; i < width; ++i)
                if (fonts[start + j * stride + column] & (128 >> i))
                    dot(port, x + i, y + j, ink);
        x += width + header[5];
        ++glyphs;
    }
    throw std::runtime_error("unterminated HUD label");
}

void Hud::sprite(Port port, int x, int y, std::span<const std::uint8_t> bytes) {
    auto word = [&]() {
        if (bytes.size() < 2)
            throw std::runtime_error("truncated HUD sprite");
        unsigned value = bytes[0] | (bytes[1] << 8);
        bytes = bytes.subspan(2);
        return value;
    };
    unsigned width = word(), height = word();
    if (width > 320 || height > 200)
        throw std::runtime_error("oversized HUD sprite");
    for (unsigned j = 0; j < height; ++j) {
        unsigned count = word(), skip = word();
        if (skip + count > width || count > bytes.size())
            throw std::runtime_error("invalid HUD sprite row");
        for (unsigned i = 0; i < count; ++i)
            if (bytes[i])
                dot(port, x + int(skip + i), y + int(j), bytes[i]);
        bytes = bytes.subspan(count);
    }
    ++sprites;
}
} // namespace fd
