// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "flight.hpp"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace fd {
namespace {
constexpr unsigned prepare = 0x1e28d;
constexpr unsigned start_view = 0xd5ec, draw = 0x60eb, finish = 0x61b1, present = 0x1e2cb;
constexpr unsigned sky = 0x8110, sky_low = 0x8262, rotate_sky = 0x1eee2, sky_done = 0xd66a;
constexpr unsigned grid = 0x99eb, face = 0x87ae, second_face = 0x8924, terrain_done = 0xd6da;
constexpr unsigned masked_copy = 0x24290;
constexpr unsigned hud_start = 0x1f58c, hud_end = 0x17862;
constexpr unsigned attitude_clear = 0x44bfb, left_cue = 0x44d0a, right_cue = 0x44d84,
                   horizon = 0x44dfe, markings = 0x44e06;
constexpr unsigned navigation = 0x212b7, warning = 0x42027, radar = 0x1a3ce, tactical = 0x41201;
constexpr unsigned display_end = 0x19b82, navigation_end = 0x219b6;
constexpr unsigned ring_start = 0x1a848, ring_end = 0x1a8e9;
constexpr unsigned compass_card = 0x209a7, tick_outer = 0x2133c, tick_inner = 0x213e8;
constexpr unsigned symbol_row = 0x1f4c2;
constexpr unsigned line = 0xb247, point = 0xb22b, label = 0xb1b4, sprite = 0xb149;

using Bytes = std::span<const std::uint8_t>;
std::uint16_t word(Bytes b, unsigned offset) { return b[offset] | (b[offset + 1] << 8); }
std::int32_t integer(Bytes b, unsigned offset) {
    return std::int32_t(word(b, offset) | (std::uint32_t(word(b, offset + 2)) << 16));
}
// Project Q14 camera coordinates relative to the complete 320x200
// framebuffer. Cockpit and external views have different origins.
Vec3 project(std::int32_t x, std::int32_t y, std::int32_t z, int cx, int cy) {
    float depth = z / 16384.f;
    return {(x / 64.f + (cx - 160) * depth) / 160, ((100 - cy) * depth - y / 64.f) / 100, depth};
}

bool full_width(Bytes viewport, const FlightFrame &frame) {
    // A radio message shortens the full-screen blit, while the
    // projection and model clip rectangle retain their full height.
    int height = !frame.panel && frame.height == 192 ? 199 : frame.height;
    return integer(viewport, 0) == 0 && integer(viewport, 4) == 0 &&
           integer(viewport, 8) == FlightFrame::width - 1 && integer(viewport, 12) == height;
}
} // namespace

FlightCapture::FlightCapture(Machine &m, const Assets &a, bool verify)
    : machine(m), assets(a), verify(verify) {
    constexpr unsigned locations[]{start_view,   sky,        sky_low,     rotate_sky,
                                   sky_done,     grid,       face,        second_face,
                                   terrain_done, draw,       finish,      masked_copy,
                                   present,      hud_start,  hud_end,     line,
                                   point,        label,      sprite,      attitude_clear,
                                   left_cue,     right_cue,  horizon,     markings,
                                   ring_start,   ring_end,   display_end, navigation,
                                   warning,      radar,      tactical,    navigation_end,
                                   compass_card, tick_outer, tick_inner,  symbol_row,
                                   prepare};
    hooks.reserve(std::size(locations));
    try {
        machine.check(uc_ctl_flush_tb(machine.uc_));
        for (unsigned pc : locations) {
            uc_hook hook;
            machine.check(uc_hook_add(machine.uc_, &hook, UC_HOOK_CODE,
                                      reinterpret_cast<void *>(callback), this, pc, pc));
            hooks.push_back(hook);
        }
    } catch (...) {
        for (auto hook : hooks)
            uc_hook_del(machine.uc_, hook);
        throw;
    }
}

FlightCapture::~FlightCapture() {
    for (auto hook : hooks)
        uc_hook_del(machine.uc_, hook);
}

const FlightFrame *FlightCapture::frame() const {
    if (!machine.program().ends_with("\\F14.EXE") || machine.video_mode() != 0x13 ||
        !displayed.serial)
        return nullptr;
    return &displayed;
}

FlightCapture::Raster FlightCapture::raster() const {
    if (held && frame())
        return *held;
    return {machine.pixels(), machine.vga_.palette()};
}

void FlightCapture::callback(uc_engine *, std::uint64_t pc, std::uint32_t, void *self) {
    auto &capture = *static_cast<FlightCapture *>(self);
    try {
        capture.observe(pc);
    } catch (const std::exception &error) {
        capture.active = false;
        if (capture.verify)
            capture.machine.fail(error.what());
        else
            capture.machine.log_once(std::string("OpenGL capture skipped frame: ") + error.what());
    }
}

void FlightCapture::observe(unsigned pc) {
    if (!overlay && (pc == point || pc == label || pc == sprite))
        return;
    auto &m = machine;
    if (!m.program().ends_with("\\F14.EXE") || m.video_mode() != 0x13) {
        active = false;
        displayed = {};
        held.reset();
        return;
    }
    if (pc == prepare) {
        // Camera changes clear the VGA page before drawing starts.
        // Keep the previous scene and its entire raster together until
        // the simulator has finished copying the new view and overlays.
        if (frame())
            held = Raster{m.pixels(), m.vga_.palette()};
        return;
    }
    unsigned ds = 16u * m.reg(UC_X86_REG_DS);
    if (pc == start_view) {
        active = false;
        pending = {};
        screens.clear();
        screen = nullptr;
        overlay = nullptr;
        pitch = 0;
        rows.clear();
        world = nullptr;
        checked_pages.clear();
        // Check the loaded Steam image before interpreting any guest structures.
        if (m.psp_ != 0x500 ||
            m.read(draw, 10) !=
                std::vector<std::uint8_t>{0xc8, 8, 0, 0, 0x57, 0x56, 0x8b, 0x36, 0xbe, 0x69} ||
            m.read(present, 6) != std::vector<std::uint8_t>{0xa1, 0xde, 0x51, 0xa3, 0x30, 0x28}) {
            m.log_once("unrecognized F14.EXE, using VGA");
            return;
        }
        return start_camera(ds);
    }
    if (pc == present) {
        held.reset();
        displayed = {};
        // The rear tactical panel has no opening onto the 3D scene.
        // Its own verified display is sufficient to publish the frame.
        bool scenery =
            !pending.scene.batches.empty() &&
            (!pending.panel || std::ranges::find(pending.window, 1) != pending.window.end());
        if (active && !overlay && !pending.after.empty() &&
            (scenery || !pending.displays.empty())) {
            displayed = std::move(pending);
            displayed.serial = ++completed;
        }
        active = false;
        return;
    }
    if (!active)
        return;
    switch (pc) {
    case hud_start: {
        auto sp = Machine::linear(m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_SP));
        // The padlock camera renders its HUD to a separate rotated page.
        if (pending.panel && Machine::linear(m.peek16(sp + 2), m.peek16(sp)) == hud_end) {
            track_changes(true);
            overlay = &pending.hud;
        }
        return;
    }
    case hud_end:
        if (overlay == &pending.hud)
            finish_hud();
        return;
    case navigation:
        return begin_display(Display::navigation);
    case warning:
        return begin_display(Display::warning);
    case radar:
        return begin_display(Display::radar);
    case tactical:
        return begin_display(Display::tactical);
    case navigation_end:
    case display_end:
        if (screen)
            finish_display();
        return;
    case tick_outer:
    case tick_inner:
    case compass_card:
        if (screen && screen->id == Display::navigation)
            capture_compass(ds, pc);
        return;
    case symbol_row:
        if (screen && screen->id == Display::tactical)
            capture_symbol();
        return;
    case ring_start:
    case ring_end:
        if (screen)
            capture_ring(ds, pc);
        return;
    case attitude_clear:
    case left_cue:
    case right_cue:
    case horizon:
    case markings:
        return capture_attitude(ds, pc);
    case point:
    case line:
        if (overlay || (pc == line && pending.panel))
            capture_stroke(pc == point);
        return;
    case label:
    case sprite:
        return capture_bitmap(ds, pc == label);
    case masked_copy:
        if (pending.panel)
            copy_mask();
        return;
    case sky:
    case sky_low:
        return sky_row(ds, pc == sky_low);
    case rotate_sky:
        return project_sky(ds);
    case sky_done: {
        auto viewport = m.read(ds + 0x10a, 20);
        if (!full_width(viewport, pending) || word(viewport, 16) != pending.cx ||
            word(viewport, 18) != pending.cy) {
            active = false;
            return;
        }
        pending.near_plane = integer(m.read(ds + 0x46, 4), 0) / 16384.f;
        if (pending.near_plane <= 0)
            throw std::runtime_error("invalid camera clipping");
        pending.background = pending.after = m.read(buffer, pending.area());
        pending.software.resize(pending.area());
        auto tint = m.read(ds + m.peek16(ds + 0x284), 256);
        std::ranges::copy(tint, pending.tint.begin());
        return;
    }
    case grid:
        return terrain_grid(ds);
    case face:
    case second_face:
        return terrain_face(ds);
    case terrain_done:
        return track_changes(pending.terrain_faces == 0);
    }
    unsigned ctx = ds + m.peek16(ds + 0x69be);
    bool nested = m.peek16(ds + 0x74) != 0;
    if (pc == draw)
        begin_object(ds, ctx, nested);
    else if (pc == finish)
        end_object(ctx, nested);
}

void FlightCapture::start_camera(unsigned ds) {
    auto &m = machine;
    if (m.peek16(ds + 0x1c84) != FlightFrame::width)
        return;
    pending.height = m.peek16(ds + 0x1c86);
    if (pending.height <= 0 || pending.height > 200)
        return;
    buffer = 16u * m.peek16(ds + 0x1ea0);
    unsigned view = m.peek16(ds + 0xae94), seat = m.peek16(ds + 0x1c76);
    if (view < 6 && seat < 2) {
        // The pilot's rear-left view uses the right-hand picture.
        static constexpr const char *names[2][6]{
            {"CPFTP1.PIC", "CPFLT1.PIC", "CPFRT1.PIC", "CPFDN1.PIC", "CPFBR1.PIC", "CPFBL1.PIC"},
            {"CPBTP1.PIC", "CPBLT1.PIC", "CPBRT1.PIC", "CPBDN1.PIC", "CPBBL1.PIC", "CPBBR1.PIC"}};
        pending.panel = &assets.cockpits.at(names[seat][view]);
        pending.window.resize(pending.area());
    } else if (pending.height != 170 && pending.height != 192 && pending.height != 199)
        return;
    active = true;
}

// The VGA jump table already has clipped, local endpoints in AX:BX and
// CX:DX. The driver keeps the port origin and current ink in its CS.
void FlightCapture::capture_stroke(bool single) {
    auto &m = machine;
    if (!overlay) {
        // Four dial routines restore the dial face, draw a needle and
        // blit the rectangle to VGA. Identify them by the far return
        // above the saved registers and line clipper's two returns.
        auto sp = Machine::linear(m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_SP));
        auto caller = Machine::linear(m.peek16(sp + 14), m.peek16(sp + 12));
        if (caller != 0x190dc && caller != 0x1920e && caller != 0x18358 && caller != 0x18ffc)
            return;
    }
    unsigned driver = 16u * m.peek16(line + 3);
    auto state = m.read(driver + 0x19b0, 14);
    if (16u * word(state, 0) != buffer || state[12] != 0x88)
        return;
    int x = word(state, 2), y = word(state, 4);
    int ax = x + m.reg(UC_X86_REG_AX), by = y + m.reg(UC_X86_REG_BX);
    Stroke stroke{ax, by, single ? ax : x + m.reg(UC_X86_REG_CX),
                  single ? by : y + m.reg(UC_X86_REG_DX), state[10]};
    if (overlay)
        overlay->strokes.push_back(stroke);
    else {
        Needle needle{stroke, {}};
        for (auto i : stroke.pixels())
            needle.under.push_back({i, m.peek8(buffer + i)});
        pending.needles.push_back(std::move(needle));
    }
}

void FlightCapture::capture_bitmap(unsigned ds, bool text) {
    auto &m = machine;
    auto sp = Machine::linear(m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_SP));
    auto args = m.read(sp + 4, 8);
    auto context = m.read(ds + word(args, 0), 18);
    if (word(context, 0) != 1)
        return;
    Hud::Port port{word(context, 2), word(context, 4), word(context, 6), word(context, 8)};
    int x = std::int16_t(word(args, 2)), y = std::int16_t(word(args, 4));
    unsigned source = word(args, 6);
    if (text) {
        if (word(context, 10) & 1)
            return;
        auto driver = 16u * m.peek16(line + 3);
        auto fonts = 16u * m.peek16(driver + 0x19b8) + 0x630;
        if (fonts >= 0xa0000)
            return;
        overlay->text(port, x, y, context[12], m.read(ds + source, 256),
                      Bytes(m.memory_ + fonts, 0xa0000 - fonts), word(context, 16));
    } else if (source && 16u * source < 0xa0000) {
        auto address = 16u * source;
        overlay->sprite(port, x, y, Bytes(m.memory_ + address, 0xa0000 - address));
    }
}

void FlightCapture::finish_hud() {
    overlay = nullptr;
    auto &m = machine;
    auto expected = pending.after;
    pending.hud.rasterize(expected);
    auto actual = m.read(buffer, pending.area());
    if (expected != actual) {
        // Keep the entire VGA HUD if a different font, sprite or
        // unsupported command would leave a hole in the native layer.
        pending.hud = {};
        if (verify) {
            unsigned i = std::ranges::mismatch(expected, actual).in1 - expected.begin();
            throw std::runtime_error(
                "HUD mismatch at " + std::to_string(i % 320) + "," + std::to_string(i / 320) +
                " expected " + std::to_string(expected[i]) + " got " + std::to_string(actual[i]));
        }
        m.log_once("unrecognized HUD draw, retaining VGA overlay");
        return;
    }
    if (verify)
        for (unsigned i = 0; i < pending.area(); ++i)
            if (actual[i] != pending.after[i])
                ++pending.hud_pixels;
    pending.after = std::move(actual);
}

// Save the instrument page after the clear (or map pass). The
// navigation display is translated to green after its drawing routine.
void FlightCapture::begin_display(Display id) {
    if (!pending.panel)
        return;
    // A view change can redraw a port before its mask is copied.
    screen = &screens.insert_or_assign(id, Screen{id}).first->second;
    if (id != Display::attitude) {
        screen->base = machine.read(buffer, 320 * 200);
        overlay = &screen->display.marks;
    }
}

void FlightCapture::finish_display() {
    auto &source = *screen;
    screen = nullptr;
    overlay = nullptr;
    auto &display = source.display;
    source.expected = source.base;
    display.marks.rasterize(source.expected);
    auto actual = machine.read(buffer, 320 * 200);
    if (source.expected != actual || source.solid_ring ||
        (source.id == Display::attitude && display.faces.size() != 3)) {
        if (verify) {
            auto i = std::ranges::mismatch(source.expected, actual).in1 - source.expected.begin();
            throw std::runtime_error("cockpit display mismatch for mask " +
                                     std::to_string(unsigned(source.id)) + " at " +
                                     std::to_string(i % 320) + "," + std::to_string(i / 320));
        }
        machine.log_once("unrecognized cockpit display, retaining VGA overlay");
        return;
    }
    if (source.id == Display::navigation) {
        auto table = machine.read(16u * machine.reg(UC_X86_REG_SS) + 0x2e3a, 256);
        for (auto &stroke : display.marks.strokes)
            stroke.color = table[stroke.color];
        source.translation = std::move(table);
    }
    source.finished = true;
}

void FlightCapture::capture_attitude(unsigned ds, unsigned pc) {
    auto &m = machine;
    auto sp = Machine::linear(m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_SP));
    if (pc == attitude_clear) {
        begin_display(Display::attitude);
        if (screen)
            screen->clear = m.peek8(sp + 10);
    } else if (screen && pc == markings) {
        screen->base = m.read(buffer, 320 * 200);
        overlay = &screen->display.marks;
    } else if (screen) {
        if (m.peek16(sp + 2) != 4)
            throw std::runtime_error("invalid attitude polygon");
        unsigned port = ds + m.peek16(sp), src = ds + m.peek16(sp + 4);
        int x = m.peek16(port + 2), y = m.peek16(port + 4);
        InstrumentDisplay::Quad quad;
        quad.color = m.peek8(sp + 6);
        for (auto &p : quad.corners) {
            p = {x + std::int16_t(m.peek16(src)), y + std::int16_t(m.peek16(src + 2))};
            src += 4;
        }
        screen->display.faces.push_back(quad);
    }
}

void FlightCapture::capture_ring(unsigned ds, unsigned pc) {
    auto &display = screen->display;
    auto count = unsigned(display.marks.strokes.size());
    if (pc == ring_start) {
        auto &m = machine;
        auto sp = Machine::linear(m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_SP)) + 4;
        auto port = ds + m.peek16(sp);
        int x = m.peek16(port + 2) + std::int16_t(m.peek16(sp + 2));
        int y = m.peek16(port + 4) + std::int16_t(m.peek16(sp + 4));
        // The final argument is a dash interval. Retain the individual
        // points for broken rings and only smooth continuous ones.
        screen->solid_ring = !m.peek16(sp + 10);
        if (screen->solid_ring)
            display.rings.push_back({{x, y}, m.peek16(sp + 6), m.peek8(sp + 8), count, 0});
    } else if (screen->solid_ring) {
        auto &ring = display.rings.back();
        ring.dots = count - ring.before;
        if (!ring.dots)
            display.rings.pop_back();
        screen->solid_ring = false;
    }
}

// The compass writes its dots directly to the page. Rotate the first
// quadrant's offsets into the other three before scaling the vertical axis.
void FlightCapture::capture_compass(unsigned ds, unsigned pc) {
    auto &m = machine;
    auto dot = [&](int offset, std::uint8_t ink) {
        int x = offset % 320, y = offset / 320;
        overlay->strokes.push_back({x, y, x, y, ink});
    };
    if (pc == compass_card) {
        auto sp = Machine::linear(m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_SP)) + 4;
        int x = m.peek16(sp + 4), row = m.peek16(sp + 6);
        int center = m.peek16(sp);
        auto ink = m.peek8(sp + 8);
        for (int dx : {x, -x})
            for (int dy : {row, -row})
                dot(center + dx + dy, ink);
    } else {
        auto bp = Machine::linear(m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_BP));
        int x = std::int16_t(m.peek16(bp - 0x16)), y = std::int16_t(m.peek16(bp - 0x14));
        int center = m.reg(UC_X86_REG_SI);
        auto ink = m.peek8(ds + 0x30a2);
        for (int sign : {1, -1}) {
            dot(center + sign * (x + 320 * (y * 7 / 8)), ink);
            dot(center + sign * (y - 320 * (x * 7 / 8)), ink);
        }
    }
}

// The tactical contact blitter supplies one source offset per column.
// The offsets are relative to the row base and wrap at 16 bits.
void FlightCapture::capture_symbol() {
    auto &m = machine;
    unsigned ss = 16u * m.reg(UC_X86_REG_SS);
    auto args = m.read(ss + m.reg(UC_X86_REG_SP) + 4, 16);
    unsigned width = word(args, 10), x = word(args, 6), y = word(args, 8);
    if (16u * word(args, 12) != buffer || width > 320 || x + width > 320 || y >= 200)
        return;
    auto offsets = m.read(ss + word(args, 4), 2 * width);
    unsigned base = 16u * word(args, 0);
    auto key = word(args, 14);
    for (unsigned i = 0; i < width; ++i) {
        auto ink = m.peek8(base + std::uint16_t(word(args, 2) + word(offsets, i * 2)));
        if (key == 0xffff || ink != std::uint8_t(key))
            overlay->dot({0, 0, 319, 199}, x + i, y, ink);
    }
}

// The cockpit blitter copies selected runs from the offscreen page.
// Instrument runs can overlap the main mask and take priority over it.
void FlightCapture::copy_mask() {
    auto &m = machine;
    auto sp = Machine::linear(m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_SP));
    auto args = m.read(sp, 8);
    auto caller = Machine::linear(word(args, 2), word(args, 0));
    if (caller < 0x17595 || caller > 0x17728)
        return;
    unsigned offset = word(args, 4);
    bool outside = offset == 0x10d0 || offset == 0x9970 || offset == 0xce7c;
    // These run lists are in conventional RAM. Bound the reader
    // to the current segment and avoid copying its unused tail.
    unsigned base = 16u * word(args, 6);
    if (base + 65536 > 0xa0000)
        throw std::runtime_error("invalid cockpit mask segment");
    auto runs = Bytes(m.memory_ + base, 65536).subspan(offset);
    apply_mask(runs, pending.window, outside);
    auto it = screens.find(Display(offset));
    if (it != screens.end() && it->second.finished) {
        auto &source = it->second;
        auto &display = source.display;
        std::vector<std::uint8_t> mask(320 * 200);
        apply_mask(runs, mask, true);
        auto actual = verify ? m.read(buffer, mask.size()) : std::vector<std::uint8_t>{};
        for (unsigned i = 0; i < mask.size(); ++i) {
            if (!mask[i])
                continue;
            auto color = source.expected[i];
            auto background = source.id == Display::attitude ? source.clear : source.base[i];
            if (!source.translation.empty()) {
                color = source.translation[color];
                background = source.translation[background];
            }
            if (verify && color != actual[i])
                throw std::runtime_error("mask " + std::to_string(offset) +
                                         " display color mismatch at " + std::to_string(i));
            display.pixels.push_back({i, color, background});
        }
        pending.displays.emplace(source.id, std::move(display));
        screens.erase(it);
    }
}

// Between native passes, retain software effects until another captured
// draw overwrites them. The guest page provides the comparison baseline.
void FlightCapture::track_changes(bool software) {
    if (pending.after.empty())
        throw std::runtime_error("missing scenery pass");
    auto pixels = machine.read(buffer, pending.area());
    for (unsigned i = 0; i < pending.area(); ++i)
        if (pixels[i] != pending.after[i])
            pending.software[i] = software;
    pending.after = std::move(pixels);
}

// Both sky samplers walk a repeating 128x128 quadrant in 8.8 fixed
// point. The low detail sampler writes each result to two columns.
void FlightCapture::sky_row(unsigned ds, bool doubled) {
    auto &m = machine;
    auto sp = Machine::linear(m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_SP));
    auto args = m.read(sp + 4, 18);
    unsigned width = word(args, 16), offset = word(args, 10);
    unsigned quadrant = (word(args, 8) - m.peek16(ds + 0x2af2)) * 16;
    if (!width || width * sky_height > 65536 || (pitch && width != pitch) || offset % width ||
        offset / width >= sky_height || (quadrant & ~0x8080u) ||
        word(args, 12) != m.peek16(ds + 0x1ea2))
        throw std::runtime_error("unexpected cloud or water page");
    if (!pitch) {
        // The game rewrites the water quadrant of CLDWTR5 in EMS.
        pending.sky_maps.resize(sky_height * 256);
        pending.sky_page = assets.cloud_page;
        pending.sky_texels = m.read(16u * m.peek16(ds + 0x2af2), 65536);
    }
    pitch = width;
    auto y = offset / pitch;
    // The translated full-detail loop writes groups of four.
    // The other loops write eight at a time and leave any tail
    // of an unaligned scratch row untouched.
    auto translation = word(args, 14);
    unsigned group = translation && !doubled ? 4 : 8;
    rows[y] = {word(args, 0),
               word(args, 2),
               2 * std::int16_t(word(args, 4)),
               2 * std::int16_t(word(args, 6)),
               quadrant,
               pitch - pitch % group,
               doubled};
    auto table = pending.sky_maps.begin() + y * 256;
    if (translation)
        std::ranges::copy(m.read(16u * translation, 256), table);
    else
        std::iota(table, table + 256, 0);
}

void FlightCapture::project_sky(unsigned ds) {
    auto &m = machine;
    // The guest updates the clip rectangle after entering the view.
    pending.cx = m.peek16(ds + 0x11a);
    pending.cy = m.peek16(ds + 0x11c);
    if (rows.empty())
        return;
    auto bp = Machine::linear(m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_BP));
    // Invert the scratch-page sampler. The VGA image has rectangular
    // pixels and the scratch image has half the horizontal resolution.
    float c = std::int16_t(m.peek16(bp - 0x42)) / 64.f;
    float s = std::int16_t(m.peek16(bp - 0x48)) / 64.f;
    float det = c * c / 2 + s * s * 8 / 9;
    if (det < 0.4f || det > 0.6f)
        throw std::runtime_error("unexpected sky rotation");
    auto scratch = verify ? m.read(16u * m.peek16(ds + 0x1ea2), pitch * sky_height)
                          : std::vector<std::uint8_t>{};
    auto &scene = pending.scene;
    for (auto &[y, row] : rows) {
        auto [u, v, du, dv, quadrant, columns, doubled] = row;
        if (verify) {
            for (unsigned x = 0; x < columns; ++x) {
                int i = doubled ? x & ~1u : x;
                int tx = ((u + i * du) >> 8) & 127, ty = ((v + i * dv) >> 8) & 127;
                auto index = pending.sky_texels[quadrant + 256 * ty + tx];
                if (pending.sky_maps[y * 256 + index] != scratch[y * pitch + x])
                    throw std::runtime_error("sky sampler mismatch on row " + std::to_string(y));
                ++pending.verified_samples;
            }
        }
        scene.batches.push_back({unsigned(scene.vertices.size()), 4});
        for (unsigned k = 0; k < 4; ++k) {
            float x = (k == 1 || k == 2) ? pitch : 0;
            float a = x - float(pitch / 2), b = y + (k >= 2 ? 0.5f : -0.5f) - sky_center;
            float dx = (c * a + s * b * 8 / 9) / det;
            float dy = (c * b / 2 - s * a) / det;
            // Each edge lies halfway to the adjacent sample. Unwrap
            // around the middle of the row so both ends use the same
            // repeat, even when the horizon crosses a texture seam.
            auto adjacent = rows.find(k < 2 ? y - 1 : y + 1);
            const auto &next = adjacent != rows.end() && adjacent->second.quadrant == quadrant
                                   ? adjacent->second
                                   : row;
            auto center = [&](int start, int step, int other, int increment) {
                int column = pitch / 2;
                float mid = (start + step * column) / 256.f;
                float adjacent_mid = (other + increment * column) / 256.f;
                return mid + 0.5f * std::remainder(adjacent_mid - mid, 128.f);
            };
            constexpr float z = 1024;
            scene.vertices.push_back(
                {{(pending.cx - 160 + dx) * z / 160, (100 - pending.cy - dy) * z / 100, z},
                 {center(u, du, next.u, next.du), center(v, dv, next.v, next.dv), a},
                 {float(assets.cloud_page), float(quadrant), float(3 + y)},
                 {(du + next.du) / 512.f, (dv + next.dv) / 512.f}});
        }
    }
}

void FlightCapture::terrain_grid(unsigned ds) {
    auto &m = machine;
    auto tiles = m.read(Machine::frame, World::bank_size);
    for (auto &[name, candidate] : assets.worlds)
        if (candidate.tiles == tiles) {
            world = &candidate;
            break;
        }
    if (!world)
        throw std::runtime_error("unknown world in EMS");
    track_changes(true);
    if (verify) {
        int x = m.peek16(ds + 0xc61c), y = m.peek16(ds + 0xc976);
        unsigned scratch = 16u * m.peek16(ds + 0x1ea2);
        auto points = m.read(scratch, 256 * 34);
        auto cells = m.read(scratch + 0x8000, 256 * 16);
        for (int i = 0; i < 256; ++i) {
            if (world->height(x + i % 16 - 8, y + i / 16 - 8) != word(points, 34 * i))
                throw std::runtime_error("WLD elevation mismatch at " + std::to_string(i));
            ++pending.verified_heights;
            if (i % 16 < 15 && i / 16 < 15) {
                auto id = world->tile(x + i % 16 - 8, y + i / 16 - 8);
                if (cells[i * 16 + 4] != id)
                    throw std::runtime_error("WLD tile mismatch at " + std::to_string(i));
                ++pending.verified_tiles;
            }
        }
    }
}

void FlightCapture::terrain_face(unsigned ds) {
    auto &m = machine;
    // At both call sites the far return address has yet to be pushed.
    auto sp = Machine::linear(m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_SP));
    auto args = m.read(sp, 14);
    unsigned count = word(args, 0), bank = m.mapped_[0].page / 4;
    if (!world || (count != 3 && count != 4) || args[8] != 6 ||
        Machine::linear(word(args, 6), word(args, 4)) != buffer ||
        Machine::linear(word(args, 12), word(args, 10)) != Machine::frame || bank < 3 ||
        bank >= 3 + World::atlas_count)
        throw std::runtime_error("unexpected terrain draw");
    unsigned page = world->first_page + bank - 3;
    if (checked_pages.insert(page).second &&
        m.read(Machine::frame, World::bank_size) != assets.textures.at(page).indices)
        throw std::runtime_error("unknown terrain page in EMS");

    auto pointers = m.read(ds + word(args, 2), count * 4);
    Command cmd{};
    cmd.op = Op::masked;
    cmd.bias = std::int8_t(args[9]);
    std::array<Vec3, 4> positions;
    for (unsigned i = 0; i < count; ++i) {
        auto p = Machine::linear(word(pointers, i * 4 + 2), word(pointers, i * 4));
        auto vertex = m.read(p, 28);
        positions[i] = project(integer(vertex, 0), integer(vertex, 4), integer(vertex, 8),
                               pending.cx, pending.cy);
        cmd.corners.push_back({std::uint8_t(i), 0, vertex[24], vertex[26]});
    }
    pending.scene.append(cmd, positions, page, true);
    ++pending.terrain_faces;
}

void FlightCapture::begin_object(unsigned ds, unsigned context, bool nested) {
    auto &m = machine;
    auto ctx = m.read(context, 0x22a);
    auto far_address = [&](unsigned offset) {
        return Machine::linear(word(ctx, offset + 2), word(ctx, offset));
    };
    auto viewport = m.read(ds + 0x10a, 20);
    if (Machine::linear(m.peek16(ds + 0xc97a), m.peek16(ds + 0xc978)) != buffer ||
        !full_width(viewport, pending)) {
        active = false;
        return;
    }
    if (!nested) {
        children.clear();
        track_changes(true);
    }

    auto address = far_address(0);
    std::array<std::uint8_t, Assets::header_size> header;
    std::ranges::copy(m.read(address, header.size()), header.begin());
    auto [first, last] = assets.images.equal_range(header);
    auto match = std::find_if(first, last, [&](const auto &entry) {
        auto &bytes = entry.second.bytes;
        return m.read(address, bytes.size()) == bytes;
    });
    if (match == last)
        throw std::runtime_error("unrecognized model in EMS");
    const auto &name = match->second.name;
    const auto &model = assets.models.at(name);
    pending.models.insert(name);
    ++pending.objects;
    Instance item;
    item.model = &model;
    item.object = word(ctx, 0x14);
    item.cache = far_address(0xc);
    item.cx = word(viewport, 16);
    item.cy = word(viewport, 18);
    item.textured = m.peek16(ds + 0x7e) == 0 && far_address(0x10) != 0;
    item.masked = m.peek16(ds + 0x80) == 0;
    float near_plane = integer(m.read(ds + 0x46, 4), 0) / 16384.f;
    if (pending.near_plane != near_plane)
        throw std::runtime_error("inconsistent camera clipping");
    auto colors = m.read(ds + m.peek16(ds + 0x2b3a), 512);
    for (unsigned i = 0; i < 256; ++i)
        item.colors[i] = word(colors, 2 * i);
    auto state = m.read(ds + word(ctx, 0x54), 2 * item.state.size());
    for (unsigned i = 0; i < item.state.size(); ++i)
        item.state[i] = std::int16_t(word(state, i * 2));

    unsigned groups = model.joints.size() + 1;
    if (groups > 5)
        throw std::runtime_error("too many guest matrices");
    std::vector<Coord> eyes(groups);
    for (unsigned g = 0; g < groups; ++g)
        for (unsigned k = 0; k < 3; ++k)
            eyes[g][k] = std::int16_t(word(ctx, 0x158 + g * 6 + k * 2));
    item.order = model.draw_order(eyes, m.peek16(ds + 0x6e));
    if (!std::ranges::equal(item.order, std::span(ctx).subspan(0x58, item.order.size())) ||
        ctx[0x58 + item.order.size()] != 255)
        throw std::runtime_error("draw order differs for " + name);

    // Combined model-to-camera matrices already include the viewport's
    // vertical scale. The guest accumulates products in 32 bits.
    auto matrices = m.read(ds + word(ctx, 0x52), 36 * groups);
    for (auto &vertex : model.vertices) {
        auto xyz = vertex.position;
        if (vertex.displacement)
            for (unsigned k = 0; k < 3; ++k)
                xyz[k] += item.state[vertex.displacement + k];
        std::array<std::int32_t, 3> camera;
        for (unsigned k = 0; k < 3; ++k) {
            std::uint32_t sum = integer(ctx, 0x16 + 12 * vertex.group + 4 * k);
            for (unsigned j = 0; j < 3; ++j)
                sum += xyz[j] * std::int16_t(word(matrices, 36 * vertex.group + 6 * j + 2 * k));
            camera[k] = std::int32_t(sum);
        }
        if (verify)
            item.camera.push_back(camera);
        item.positions.push_back(project(camera[0], camera[1], camera[2], item.cx, item.cy));
    }
    if (nested) {
        auto offset = std::uint16_t(item.object - parent.object);
        if (offset % 24)
            throw std::runtime_error("misaligned attachment");
        children.emplace(offset / 24, std::move(item));
    } else
        parent = std::move(item);
}

void FlightCapture::check_vertices(const Instance &item) {
    auto cache = machine.read(item.cache, 32 * item.camera.size());
    for (unsigned i = 0; i < item.camera.size(); ++i) {
        unsigned p = 32 * i;
        auto flags = word(cache, p + 30);
        if (!(flags & 0x40))
            continue;
        auto &v = item.camera[i];
        for (unsigned k = 0; k < 3; ++k)
            if (v[k] != integer(cache, p + 4 * k))
                throw std::runtime_error("camera transform differs from vertex cache");
        if (flags & 0x1000) {
            auto divisor = v[2] >> 8;
            if (divisor <= 0 || v[0] / divisor + item.cx != integer(cache, p + 12) ||
                v[1] / divisor + item.cy != integer(cache, p + 16))
                throw std::runtime_error("projection differs from vertex cache");
            ++pending.verified_vertices;
        }
    }
}

void FlightCapture::end_object(unsigned context, bool nested) {
    if (nested) {
        if (verify) {
            auto offset = std::uint16_t(machine.peek16(context + 0x14) - parent.object);
            check_vertices(children.at(offset / 24));
        }
        return;
    }
    if (verify)
        check_vertices(parent);
    submit(parent);
    track_changes(false);
}

void FlightCapture::submit(const Instance &item) {
    auto &model = *item.model;
    unsigned page = model.texture.empty() ? 0 : assets.pages.at(model.texture);
    for (auto id : item.order)
        for (auto &cmd : model.nodes[id].commands) {
            if (!cmd.enabled(item.state))
                continue;
            if (cmd.op == Op::attachment) {
                if (&item == &parent && children.contains(cmd.attachment))
                    submit(children.at(cmd.attachment));
            } else
                pending.scene.append(cmd, item.positions, page, item.textured, item.masked,
                                     item.colors[cmd.color]);
        }
}
} // namespace fd
