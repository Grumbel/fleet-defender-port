// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "machine.hpp"
#include "model.hpp"
#include <algorithm>

namespace fd {
// Observe F14.EXE at the entry to the command interpreter. Restrict guest
// addresses and the Unicorn instruction hook to this Steam integration test.
class DrawOrderProbe {
    Machine &m;
    uc_hook hook;
    std::map<std::string, std::vector<std::uint8_t>> files;
    std::set<std::string> seen;

    void compare() {
        auto ds = 16u * m.reg(UC_X86_REG_DS);
        auto ctx = ds + m.peek16(ds + 0x69be);
        auto address = Machine::linear(m.peek16(ctx + 2), m.peek16(ctx));
        auto header = m.read(address, 22);
        for (auto &[name, data] : files) {
            if (data.size() < 22 || !std::ranges::equal(header, std::span(data).first(22)) ||
                m.read(address, data.size()) != data)
                continue;
            auto model = decode_3dz(data);
            std::vector<Coord> eyes(model.joints.size() + 1);
            unsigned p = ctx + 0x158;
            for (auto &eye : eyes)
                for (auto &axis : eye) {
                    axis = std::int16_t(m.peek16(p));
                    p += 2;
                }
            auto order = model.draw_order(eyes, m.peek16(ds + 0x6e));
            order.push_back(255);
            if (order != m.read(ctx + 0x58, order.size()))
                throw std::runtime_error("draw order differs for " + name);
            seen.insert(name);
            return;
        }
    }

    static void callback(uc_engine *, std::uint64_t, std::uint32_t, void *self) {
        auto &probe = *static_cast<DrawOrderProbe *>(self);
        try {
            probe.compare();
        } catch (const std::exception &error) {
            probe.m.fail(error.what());
        }
    }

  public:
    DrawOrderProbe(Machine &machine, Drive &drive) : m(machine) {
        constexpr unsigned entry = 0x60eb;
        const std::vector<std::uint8_t> signature{0xc8, 8,    0,    0,    0x57,
                                                  0x56, 0x8b, 0x36, 0xbe, 0x69};
        if (m.read(entry, signature.size()) != signature)
            throw std::runtime_error("unrecognized F14.EXE command interpreter");
        for (auto name :
             {"F14R09C.3DZ", "F14L09C.3DZ", "F14MNS1H.3DZ", "F14MPS1H.3DZ", "F14LT103.3DZ",
              "F14RT103.3DZ", "SDWNDR3.3DZ", "SPARROW3.3DZ", "FUELTANK.3DZ"})
            files.emplace(name, drive.load(name));
        m.check(uc_ctl_flush_tb(m.uc_));
        m.check(uc_hook_add(m.uc_, &hook, UC_HOOK_CODE, reinterpret_cast<void *>(callback), this,
                            entry, entry));
    }
    ~DrawOrderProbe() { uc_hook_del(m.uc_, hook); }
    DrawOrderProbe(const DrawOrderProbe &) = delete;
    void verify() const {
        for (auto &[name, data] : files)
            if (!seen.contains(name))
                throw std::runtime_error("no F5 draw observed for " + name);
    }
};
} // namespace fd
