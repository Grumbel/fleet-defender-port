// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <array>
#include <cstdint>
#include <deque>
#include <span>
#include <vector>

namespace fd {

// The Gold sound driver plays unsigned 8-bit PCM in single-cycle DMA
// blocks. The interrupt at the end of each block lets it feed the next.
class SoundBlaster {
  public:
    static bool handles(std::uint16_t port);
    std::uint8_t in(std::uint16_t port);
    void out(std::uint16_t port, std::uint8_t value);
    void advance(std::uint64_t now_us, std::span<const std::uint8_t> ram);
    bool irq() const { return irq_; }
    unsigned until_irq_us() const;
    std::vector<std::int16_t> take_audio();

  private:
    struct Channel {
        std::uint16_t address = 0, count = 0;
        std::uint8_t page = 0;
        bool masked = true;
    };
    std::array<Channel, 4> dma_{};
    bool high_ = false, irq_ = false, speaker_ = false, paused_ = false;
    unsigned channel_ = 1, remaining_ = 0, period_ = 90, phase_ = 0;
    std::uint8_t command_ = 0;
    unsigned parameters_ = 0, length_ = 0;
    std::deque<std::uint8_t> reply_;
    std::array<std::uint8_t, 256> mixer_{};
    std::uint8_t index_ = 0;
    std::uint64_t frames_ = 0;
    std::vector<std::int16_t> audio_;
    void dsp(std::uint8_t value);
};

} // namespace fd
