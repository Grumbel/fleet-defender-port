// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "machine.hpp"
#include "pacing.hpp"
#include "png.hpp"
#include "sdl_host.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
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
  --opengl             render flight views in OpenGL (experimental)
  --fullscreen         start fullscreen (Alt+Enter toggles)
  --square-pixels      show the original 320x200 pixels without 4:3 correction
  --joystick NAME      use a matching joystick or "none"
  --mute               disable audio output
  --state-dir DIR      store writes here (default $XDG_STATE_HOME/fleet-defender-port)
  --cycles N|max       instructions per ms or adaptive flight speed
                       (max for interactive OpenGL, otherwise 18000)
  --stats              log flight timing and render every headless OpenGL update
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
    bool headless = false, skip = false, stats = false;
    std::optional<bool> adaptive;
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
        else if (arg == "--stats")
            stats = true;
        else if (arg == "--cycles") {
            auto value = next();
            adaptive = value == "max";
            config.cycles_per_ms = *adaptive ? Machine::Config{}.cycles_per_ms : number(value);
        } else if (arg == "--state-dir")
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
    const bool auto_speed = adaptive.value_or(options.opengl && !headless);
    unsigned rate = config.cycles_per_ms;
    auto deadline = Clock::now();
    FlightTiming timing;
    unsigned completed = 0;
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
        auto begin = Clock::now();
        machine.run_until(target);
        auto audio = machine.take_audio();
        if (!headless)
            host->play(audio);
        auto draw = Clock::now();
        if (!headless || (stats && options.opengl))
            host->present(machine);
        auto end = Clock::now();

        if (auto_speed || stats) {
            unsigned frames = options.opengl ? host->native_frames() : 0;
            if (machine.program().ends_with("\\F14.EXE") && (!options.opengl || frames)) {
                timing.elapsed += target - time;
                timing.work += end - begin;
                timing.drawing += end - draw;
                timing.scenes += frames - completed;
            } else {
                timing = {};
                if (rate != config.cycles_per_ms) {
                    rate = config.cycles_per_ms;
                    machine.set_cycles_per_ms(rate);
                }
            }
            completed = frames;
            if (timing.elapsed >= 500000) {
                if (stats) {
                    std::cerr << target / 1000 << " ms, " << rate << " cycles/ms, " << std::fixed
                              << std::setprecision(1);
                    if (options.opengl)
                        std::cerr << timing.fps() << " scenes/s, ";
                    std::cerr << (timing.load() - timing.render_load()) * 100 << "% guest, "
                              << timing.render_load() * 100 << "% presentation\n";
                }
                if (auto_speed) {
                    rate = timing.next_rate(rate, config.cycles_per_ms, options.opengl);
                    machine.set_cycles_per_ms(rate);
                }
                timing = {};
            }
        }
        if (!headless) {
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
