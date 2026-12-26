// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "flight.hpp"
#include <algorithm>

namespace fd {
namespace {
constexpr unsigned start_view = 0xd5ec, draw = 0x60eb, finish = 0x61b1, present = 0x1e2cb;
constexpr unsigned area = FlightFrame::width * FlightFrame::height;

using Bytes = std::span<const std::uint8_t>;
std::uint16_t word(Bytes b, unsigned offset) { return b[offset] | (b[offset + 1] << 8); }
std::int32_t integer(Bytes b, unsigned offset) {
    return std::int32_t(word(b, offset) | (std::uint32_t(word(b, offset + 2)) << 16));
}
} // namespace

FlightCapture::FlightCapture(Machine &m, const Assets &a, bool verify)
    : machine(m), assets(a), verify(verify) {
    hooks.reserve(4);
    try {
        machine.check(uc_ctl_flush_tb(machine.uc_));
        for (unsigned pc : {start_view, draw, finish, present}) {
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
        displayed.scene.batches.empty())
        return nullptr;
    return &displayed;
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
    auto &m = machine;
    if (!m.program().ends_with("\\F14.EXE") || m.video_mode() != 0x13) {
        active = false;
        displayed = {};
        return;
    }
    unsigned ds = 16u * m.reg(UC_X86_REG_DS);
    if (pc == start_view) {
        active = false;
        pending = {};
        // Check the loaded Steam image before interpreting any guest structures.
        if (m.psp_ != 0x500 ||
            m.read(draw, 10) !=
                std::vector<std::uint8_t>{0xc8, 8, 0, 0, 0x57, 0x56, 0x8b, 0x36, 0xbe, 0x69} ||
            m.read(present, 6) != std::vector<std::uint8_t>{0xa1, 0xde, 0x51, 0xa3, 0x30, 0x28}) {
            m.log_once("unrecognized F14.EXE, using VGA");
            return;
        }
        // Only the full-width external view has this buffer layout.
        active = m.peek16(ds + 0x1c84) == 320 && m.peek16(ds + 0x1c86) == 170;
        buffer = 16u * m.peek16(ds + 0x1ea0);
        return;
    }
    if (pc == present) {
        displayed = {};
        if (active && !pending.scene.batches.empty()) {
            displayed = std::move(pending);
            displayed.serial = ++completed;
        }
        active = false;
        return;
    }
    if (!active)
        return;
    unsigned ctx = ds + m.peek16(ds + 0x69be);
    bool nested = m.peek16(ds + 0x74) != 0;
    if (pc == draw)
        begin_object(ds, ctx, nested);
    else
        end_object(ctx, nested);
}

void FlightCapture::begin_object(unsigned ds, unsigned context, bool nested) {
    auto &m = machine;
    auto ctx = m.read(context, 0x22a);
    auto far_address = [&](unsigned offset) {
        return Machine::linear(word(ctx, offset + 2), word(ctx, offset));
    };
    auto viewport = m.read(ds + 0x10a, 20);
    if (Machine::linear(m.peek16(ds + 0xc97a), m.peek16(ds + 0xc978)) != buffer ||
        integer(viewport, 0) != 0 || integer(viewport, 4) != 0 || integer(viewport, 8) != 319 ||
        integer(viewport, 12) != 170) {
        active = false;
        return;
    }
    if (!nested) {
        children.clear();
        auto before = m.read(buffer, area);
        if (pending.background.empty()) {
            pending.background = std::move(before);
            auto tint = m.read(ds + m.peek16(ds + 0x284), 256);
            std::ranges::copy(tint, pending.tint.begin());
        } else {
            // Preserve software draws interleaved with model calls.
            for (unsigned i = 0; i < area; ++i)
                if (before[i] != pending.after[i])
                    pending.background[i] = before[i];
        }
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
    if (near_plane <= 0 || (pending.near_plane && pending.near_plane != near_plane))
        throw std::runtime_error("inconsistent camera clipping");
    pending.near_plane = near_plane;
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
        float x = camera[0] / 16384.f, y = camera[1] / 16384.f, z = camera[2] / 16384.f;
        // Homogeneous x and y relative to the complete 320x200 framebuffer.
        item.positions.push_back(
            {(256 * x + (item.cx - 160) * z) / 160, ((100 - item.cy) * z - 256 * y) / 100, z});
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
    pending.after = machine.read(buffer, area);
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
