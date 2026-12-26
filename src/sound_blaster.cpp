// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "sound_blaster.hpp"
#include <utility>

namespace fd {

bool SoundBlaster::handles(std::uint16_t port) {
    return port < 8 || (port >= 0x0a && port <= 0x0c) || port == 0x81 || port == 0x82 ||
           port == 0x83 || port == 0x87 || (port >= 0x224 && port <= 0x226) || port == 0x22a ||
           port == 0x22c || port == 0x22e;
}

std::uint8_t SoundBlaster::in(std::uint16_t port) {
    if (port < 8) {
        const auto &c = dma_[port / 2];
        const auto value = port & 1 ? c.count : c.address;
        high_ = !high_;
        return high_ ? value & 255 : value >> 8;
    }
    switch (port) {
    case 0x224:
        return index_;
    case 0x225:
        return mixer_[index_];
    case 0x22a:
        if (!reply_.empty()) {
            auto value = reply_.front();
            reply_.pop_front();
            return value;
        }
        return 0xff;
    case 0x22c:
        return 0; // ready for commands
    case 0x22e:
        irq_ = false;
        return reply_.empty() ? 0 : 0x80;
    default:
        return 0xff;
    }
}

void SoundBlaster::out(std::uint16_t port, std::uint8_t value) {
    if (port < 8) {
        auto &c = dma_[port / 2];
        auto &word = port & 1 ? c.count : c.address;
        word = high_ ? (word & 255) | value << 8 : value;
        high_ = !high_;
        return;
    }
    switch (port) {
    case 0x0a:
        dma_[value & 3].masked = value & 4;
        break;
    case 0x0b:
        channel_ = value & 3;
        break;
    case 0x0c:
        high_ = false;
        break;
    case 0x87:
        dma_[0].page = value;
        break;
    case 0x83:
        dma_[1].page = value;
        break;
    case 0x81:
        dma_[2].page = value;
        break;
    case 0x82:
        dma_[3].page = value;
        break;
    case 0x224:
        index_ = value;
        break;
    case 0x225:
        mixer_[index_] = value;
        break;
    case 0x226:
        if (value & 1) {
            remaining_ = parameters_ = 0;
            irq_ = speaker_ = paused_ = false;
            reply_.clear();
        } else
            reply_.push_back(0xaa);
        break;
    case 0x22c:
        dsp(value);
        break;
    }
}

void SoundBlaster::dsp(std::uint8_t value) {
    if (parameters_) {
        --parameters_;
        if (command_ == 0x40)
            period_ = 256 - value;
        else if (parameters_)
            length_ = value;
        else {
            remaining_ = 1 + length_ + (value << 8);
            phase_ = 0;
            paused_ = false;
        }
        return;
    }
    command_ = value;
    switch (value) {
    case 0x14:
        parameters_ = 2;
        break; // length minus one
    case 0x40:
        parameters_ = 1;
        break; // time constant
    case 0xd0:
        paused_ = true;
        break;
    case 0xd4:
        paused_ = false;
        break;
    case 0xd1:
        speaker_ = true;
        break;
    case 0xd3:
        speaker_ = false;
        break;
    case 0xe1:
        reply_ = {3, 2};
        break; // Sound Blaster Pro 2
    }
}

unsigned SoundBlaster::until_irq_us() const {
    if (!remaining_ || paused_ || dma_[channel_].masked)
        return 1000000;
    return remaining_ * period_ - phase_ / 48;
}

void SoundBlaster::advance(std::uint64_t now_us, std::span<const std::uint8_t> ram) {
    // At 48 kHz one output frame lasts 1000/48 microseconds. The DSP
    // period is integral microseconds per input byte.
    const auto target = now_us * 48 / 1000;
    auto &c = dma_[channel_];
    while (frames_ < target) {
        int sample = 0;
        if (remaining_ && !paused_ && !c.masked) {
            const unsigned at = c.page * 65536u + c.address;
            if (speaker_ && at < ram.size())
                sample = (int(ram[at]) - 128) * 128;
            phase_ += 1000;
            while (phase_ >= 48 * period_ && remaining_ && !c.masked) {
                phase_ -= 48 * period_;
                ++c.address;
                if (!c.count--)
                    c.masked = true;
                if (!--remaining_)
                    irq_ = true;
            }
        }
        audio_.push_back(sample);
        ++frames_;
    }
}

std::vector<std::int16_t> SoundBlaster::take_audio() { return std::exchange(audio_, {}); }

} // namespace fd
