// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>

namespace fd {
// Wall time consumed per half second of guest time, excluding the host's
// pacing sleep. Measure scene completions separately from window swaps.
struct FlightTiming {
    using Clock = std::chrono::steady_clock;
    std::uint64_t elapsed = 0;
    Clock::duration work{}, drawing{};
    unsigned scenes = 0;

    double load() const {
        return std::chrono::duration<double, std::micro>(work).count() / elapsed;
    }
    double render_load() const {
        return std::chrono::duration<double, std::micro>(drawing).count() / elapsed;
    }
    double fps() const { return scenes * 1e6 / elapsed; }

    unsigned next_rate(unsigned rate, unsigned baseline, bool capture) const {
        // Keep the original speed as a floor. Allow some scheduling
        // jitter before backing off and limit changes on a camera cut.
        if (load() > 0.98)
            return std::max(baseline, unsigned(rate * std::max(0.75, 0.88 / load())));
        // F14 waits for at least two 60 Hz timer ticks per update. Stop
        // increasing the budget at that limit or when capture is idle.
        if (capture && (!scenes || fps() >= 29))
            return rate;
        if (load() < 0.85)
            return std::min(baseline * 6,
                            unsigned(rate * std::min(1.5, 0.93 / std::max(load(), 0.01))));
        return rate;
    }
};
} // namespace fd
