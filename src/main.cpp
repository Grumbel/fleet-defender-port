// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "machine.hpp"
#include "png.hpp"
#include "sdl_host.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <thread>

namespace fs = std::filesystem;
using namespace fd;

namespace {
fs::path home() {
    if (const char *dir = std::getenv("HOME"); dir && *dir)
        return dir;
    throw std::runtime_error("HOME is unset, specify the game directory and --state-dir");
}

fs::path default_state() {
    if (const char *dir = std::getenv("XDG_STATE_HOME"); dir && *dir)
        return fs::path(dir) / "fleet-defender-port";
    return home() / ".local/state/fleet-defender-port";
}

unsigned number(std::string_view text) {
    unsigned value;
    const auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, value);
    if (result.ec != std::errc{} || result.ptr != end)
        throw std::runtime_error("invalid number: " + std::string(text));
    return value;
}

void screenshot(Machine &machine, const fs::path &path, SdlHost *gl) {
    auto png = gl ? gl->capture_png(machine)
                  : encode_png(machine.width(), machine.height(), machine.pixels());
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char *>(png.data()), png.size());
    file.close();
    if (!file)
        throw std::runtime_error("cannot write " + path.string());
}

constexpr char help[] = R"(Usage: fleet-defender-port [OPTION]... [STEAM_DIRECTORY]

Run Fleet Defender Gold from the directory containing F14GOLD and CD.
The default is ~/games/SteamLibrary/steamapps/common/Fleet Defender

  --skip-intro         skip the opening movie
  --opengl             render external scenery and models in OpenGL (experimental)
  --fullscreen         start fullscreen (Alt+Enter toggles)
  --square-pixels      show the original 320x200 pixels without 4:3 correction
  --joystick NAME      use a matching joystick or "none"
  --mute               disable audio output
  --state-dir DIR      store writes here (default $XDG_STATE_HOME/fleet-defender-port)
  --cycles N           approximate instructions per millisecond (default 18000)
  --headless           run without a visible window, as fast as possible with a fixed clock
  --run-ms N           stop after N emulated milliseconds
  --key MS:KEY         press a key at MS for 100 milliseconds
  --screenshot MS:PNG  save VGA or the --opengl framebuffer at MS
  --trace              log DOS calls
  --help               show this help
)";
} // namespace

int main(int argc, char **argv) try {
    HostOptions options;
    Machine::Config config;
    fs::path game, state;
    bool headless = false, skip = false;
    std::uint64_t limit = 0;
    struct Event {
        std::uint16_t key;
        bool down;
        fs::path path;
    };
    std::multimap<std::uint64_t, Event> events;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        auto next = [&]() -> std::string_view {
            if (++i == argc)
                throw std::runtime_error("missing argument for " + std::string(arg));
            return argv[i];
        };
        if (arg == "--help" || arg == "-h") {
            std::cout << help;
            return 0;
        } else if (arg == "--headless")
            headless = true;
        else if (arg == "--skip-intro")
            skip = true;
        else if (arg == "--opengl")
            options.opengl = true;
        else if (arg == "--fullscreen")
            options.fullscreen = true;
        else if (arg == "--square-pixels")
            options.square_pixels = true;
        else if (arg == "--mute")
            options.mute = true;
        else if (arg == "--joystick")
            options.joystick = next();
        else if (arg == "--trace")
            config.trace = true;
        else if (arg == "--cycles")
            config.cycles_per_ms = number(next());
        else if (arg == "--state-dir")
            state = next();
        else if (arg == "--run-ms") {
            limit = number(next()) * 1000ull;
            if (!limit)
                throw std::runtime_error("--run-ms must be positive");
        } else if (arg == "--key" || arg == "--screenshot") {
            const auto spec = next();
            const auto colon = spec.find(':');
            if (colon == spec.npos || colon + 1 == spec.size())
                throw std::runtime_error("expected MS:VALUE for " + std::string(arg));
            const auto time = number(spec.substr(0, colon)) * 1000ull;
            const auto value = spec.substr(colon + 1);
            if (arg == "--key") {
                const auto key = key_by_name(value);
                if (!key)
                    throw std::runtime_error("unknown key: " + std::string(value));
                events.emplace(time, Event{*key, true, {}});
                events.emplace(time + 100000, Event{*key, false, {}});
            } else
                events.emplace(time, Event{0, false, value});
        } else if (arg.starts_with('-') || !game.empty())
            throw std::runtime_error("unexpected argument: " + std::string(arg));
        else
            game = arg;
    }
    if (game.empty())
        game = home() / "games/SteamLibrary/steamapps/common/Fleet Defender";
    if (state.empty())
        state = default_state();
    Drive drive(game / "F14GOLD", state, game / "CD");
    if (!drive.exists("F14.COM"))
        throw std::runtime_error("missing F14GOLD/F14.COM in " + game.string());
    config.start_time = headless ? 788918400 : std::time(nullptr);
    Machine machine(drive, config);
    if (skip)
        machine.skip_program(drive.resolve("PLAYFLC.EXE"), 0);
    machine.start("F14.COM", "");
    std::unique_ptr<SdlHost> host;
    options.hidden = headless;
    if (!headless || options.opengl)
        host = std::make_unique<SdlHost>(options, machine, drive);

    using Clock = std::chrono::steady_clock;
    auto deadline = Clock::now();
    for (std::uint64_t time = 0; !machine.exited();) {
        while (!events.empty() && events.begin()->first <= time) {
            auto event = events.extract(events.begin());
            const auto &e = event.mapped();
            if (e.key)
                machine.key(e.key, e.down);
            else
                screenshot(machine, e.path, options.opengl ? host.get() : nullptr);
        }
        if ((limit && time >= limit) || (!headless && !host->poll(machine)))
            break;
        auto target = time + Vga::frame_us;
        if (limit)
            target = std::min(target, limit);
        if (!events.empty())
            target = std::min(target, events.begin()->first);
        machine.run_until(target);
        auto audio = machine.take_audio();
        if (!headless) {
            host->play(audio);
            host->present(machine);
            deadline += std::chrono::microseconds(target - time);
            deadline = std::max(deadline, Clock::now() - std::chrono::milliseconds(100));
            std::this_thread::sleep_until(deadline);
        }
        time = target;
    }
    if (headless || config.trace)
        std::cerr << machine.now_us() / 1000 << " ms, mode " << std::hex << machine.video_mode()
                  << ", " << machine.describe_cpu() << '\n';
    if (options.opengl && (headless || config.trace))
        std::cerr << std::dec << host->native_frames() << " native flight frames captured\n";
    return machine.exit_code();
} catch (const std::exception &error) {
    std::cerr << "fleet-defender-port: " << error.what() << '\n';
    return 1;
}
