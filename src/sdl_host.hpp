// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace fd {
class Machine;
class Drive;

struct HostOptions {
    bool fullscreen = false, mute = false, square_pixels = false;
    bool opengl = false, hidden = false;
    std::string joystick; // part of a name, "none", or empty for the default
};

// Window, sound and input. Knows the machine only through its host-side
// interface, so another presentation can replace it.
class SdlHost {
  public:
    SdlHost(const HostOptions &options, Machine &machine, const Drive &drive);
    ~SdlHost();
    SdlHost(const SdlHost &) = delete;
    SdlHost &operator=(const SdlHost &) = delete;
    bool poll(Machine &machine); // false when the user closed the window

    void present(Machine &machine);
    std::vector<std::uint8_t> capture_png(Machine &machine);
    unsigned native_frames() const;
    void play(std::span<const std::int16_t> audio);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace fd
