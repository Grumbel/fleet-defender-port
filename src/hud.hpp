// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace fd {
// Integer endpoints in the 320x200 VGA coordinate system, inclusive.
struct Stroke {
    int x0, y0, x1, y1;
    std::uint8_t color;
    bool bitmap = false;

    // Reproduce the driver's choice of pixels for comparison and for
    // removing a software needle from its dial before drawing in GL.
    std::vector<unsigned> pixels() const;
};

struct DialPixel {
    unsigned offset;
    std::uint8_t color;
};

struct Needle {
    Stroke stroke;
    std::vector<DialPixel> under;
};

struct Hud {
    struct Port {
        int x, y, right, bottom; // origin and inclusive local limits
    };
    std::vector<Stroke> strokes;
    unsigned glyphs = 0, sprites = 0;

    void text(Port port, int x, int y, std::uint8_t color, std::span<const std::uint8_t> string,
              std::span<const std::uint8_t> fonts, unsigned id);
    void sprite(Port port, int x, int y, std::span<const std::uint8_t> bytes);
    void rasterize(std::span<std::uint8_t> image) const;

    void dot(Port port, int x, int y, std::uint8_t color);
};

// The cockpit blitter identifies each opening by its run list offset.
enum class Display : unsigned {
    attitude = 0x917c,
    navigation = 0,
    warning = 0x8d0a,
    radar = 0x3706,
    tactical = 0x9a74
};

struct InstrumentDisplay {
    struct Point {
        int x, y;
    };
    struct Quad {
        std::array<Point, 4> corners;
        std::uint8_t color;
    };
    struct Ring {
        Point center;
        int radius;
        std::uint8_t color;
        unsigned before, dots;
    };
    struct Pixel {
        unsigned offset;
        std::uint8_t color, background;
    };
    std::vector<Quad> faces;
    std::vector<Ring> rings;
    std::vector<Pixel> pixels;
    Hud marks;
};
} // namespace fd
