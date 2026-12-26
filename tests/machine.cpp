// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "machine.hpp"
#include "flight.hpp"
#include "pacing.hpp"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace fd;

namespace fd {
// Scramble starts over the clouds. For a second sample, place just
// the external camera below the clouds over the USAN01 mainland.
class TerrainTestCamera {
    Machine &machine;
    uc_hook hook;
    static void move(uc_engine *, std::uint64_t, std::uint32_t, void *self) {
        auto &m = *static_cast<Machine *>(self);
        try {
            auto sp = Machine::linear(m.reg(UC_X86_REG_SS), m.reg(UC_X86_REG_SP));
            // A 45-degree bank exercises the inclusive last scratch row.
            m.poke16(sp + 8, 0x2000);
            unsigned dst = sp + 4 + 3 * 2;
            for (unsigned value : {30 * 4096, 0x100000 - 42 * 4096, 1000}) {
                m.poke16(dst, value);
                m.poke16(dst + 2, value >> 16);
                dst += 4;
            }
        } catch (const std::exception &error) {
            m.fail(error.what());
        }
    }

  public:
    explicit TerrainTestCamera(Machine &m) : machine(m) {
        m.check(uc_ctl_flush_tb(m.uc_));
        m.check(uc_hook_add(m.uc_, &hook, UC_HOOK_CODE, reinterpret_cast<void *>(move), &m, 0xd5ec,
                            0xd5ec));
    }
    ~TerrainTestCamera() { uc_hook_del(machine.uc_, hook); }
};
} // namespace fd

namespace {
void require(bool ok, const char *why) {
    if (!ok)
        throw std::runtime_error(why);
}

struct TempDir {
    fs::path path;
    TempDir() {
        auto name = (fs::temp_directory_path() / "fleet-defender-XXXXXX").string();
        require(::mkdtemp(name.data()), "mkdtemp failed");
        path = name;
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void test_pacing() {
    using namespace std::chrono_literals;
    FlightTiming timing{500000, 200ms, 50ms, 6};
    require(timing.fps() == 12 && timing.render_load() == 0.1, "flight timing");
    require(timing.next_rate(18000, 18000, true) == 27000, "no CPU speedup");
    timing.scenes = 15;
    require(timing.next_rate(54000, 18000, true) == 54000, "speedup at simulator limit");
    timing.work = 600ms;
    require(timing.next_rate(54000, 18000, true) < 54000, "no overload recovery");
    require(timing.next_rate(18000, 18000, true) == 18000, "lost baseline speed");
}

void test_dos(const fs::path &program) {
    TempDir temp;
    const auto game = temp.path / "game", cd = temp.path / "cd", state = temp.path / "state";
    fs::create_directory(game);
    fs::create_directory(cd);
    fs::copy_file(program, game / "Probe.com");
    std::ofstream(game / "Pilot.Dat") << "A";
    std::ofstream(cd / "Test.bin") << "D";
    Drive drive(game, state, cd);
    require(drive.resolve("pilot.dat") == "C:\\F14GOLD\\PILOT.DAT", "DOS working directory");
    const int file = drive.open("PILOT.DAT", 2);
    require(::write(file, "B", 1) == 1, "write failed");
    ::close(file);
    require(std::ifstream(game / "Pilot.Dat").get() == 'A', "modified the original");
    require(drive.load("pilot.dat").at(0) == 'B', "state file not visible");
    require(drive.load("d:/test.bin").at(0) == 'D', "CD not visible");
    for (auto path : {"D:\\test.bin", "..\\bad.txt", "C:\\bad.txt"}) {
        try {
            ::close(drive.create(path, false));
            throw std::runtime_error("write escaped the state directory");
        } catch (const DosError &error) {
            require(error.code == 5, "unexpected DOS error");
        }
    }

    Machine machine(drive, {});
    machine.start("PROBE.COM", "");
    machine.run_until(10000);
    require(!machine.exited() && machine.video_mode() == 0x13, "DOS or EMS probe failed");
    machine.move_mouse(.75, .75);
    machine.mouse_button(0, true);
    machine.set_cycles_per_ms(54000);
    constexpr auto edge = Vga::next_retrace(0);
    machine.run_until(edge - 10);
    require(!machine.exited() && machine.read(0xa0000, 1)[0] == 0, "early VGA retrace");
    machine.run_until(edge + 100);
    require(machine.read(0xa0000, 1)[0] == 42, "missed VGA retrace");
    require(machine.exited() && !machine.exit_code(), "mouse callback or register restore failed");
}

void test_sound() {
    SoundBlaster card;
    card.out(0x226, 1);
    card.out(0x226, 0);
    require(card.in(0x22e) == 0x80 && card.in(0x22a) == 0xaa, "DSP reset");
    // DMA channel 3, two bytes starting at offset one, 10 kHz.
    card.out(0x0b, 0x4b);
    card.out(0x0c, 0);
    card.out(6, 1);
    card.out(6, 0);
    card.out(7, 1);
    card.out(7, 0);
    card.out(0x0a, 3);
    for (auto byte : {0xd1, 0x40, 156, 0x14, 1, 0})
        card.out(0x22c, byte);
    constexpr std::uint8_t samples[]{128, 255, 0};
    card.advance(125, samples);
    require(!card.irq(), "early interrupt");
    card.advance(250, samples);
    require(card.irq(), "missing DMA interrupt");
    card.in(0x22e);
    require(!card.irq(), "interrupt not acknowledged");
    auto audio = card.take_audio();
    require(audio.size() == 12 && audio[0] > 0 && audio[6] < 0 && !audio[11], "PCM playback");
}

// Optional integration test. The supplied Steam files stay outside the build.
void test_steam(const fs::path &game) {
    TempDir temp;
    Drive drive(game / "F14GOLD", temp.path, game / "CD");
    Machine machine(drive, {.start_time = 788918400});
    machine.start("F14.COM", "");
    bool audible = false;
    std::uint64_t time = 0;
    auto run = [&](unsigned ms) {
        const auto end = time + ms * 1000u;
        while (time < end) {
            time = std::min(time + Vga::frame_us, end);
            machine.run_until(time);
            require(!machine.exited(), "game exited unexpectedly");
            auto audio = machine.take_audio();
            audible |= std::ranges::any_of(audio, [](auto s) { return s > 100 || s < -100; });
        }
    };
    auto key = [&](const char *name) {
        auto scan = key_by_name(name).value();
        machine.key(scan, true);
        run(100);
        machine.key(scan, false);
    };
    run(2300);
    require(machine.program().ends_with("\\PLAYFLC.EXE"), "intro missing");
    key("esc");
    run(3000);
    require(machine.program().ends_with("\\F.EXE") && machine.video_mode() == 0x13, "menu missing");
    require(audible, "silent intro and menu");
    machine.move_mouse(284. / 320, 138. / 200);
    machine.mouse_button(0, true);
    run(150);
    machine.mouse_button(0, false);
    run(1500);
    key("t");
    run(10000);
    require(machine.program().ends_with("\\F14.EXE") && machine.video_mode() == 0x13,
            "flight missing");
    auto green = [&] {
        return std::ranges::count_if(machine.pixels(), [](auto p) {
            return (p & 0x00ff00) >= 0x008000 && (p & 0xff00ff) == 0;
        });
    };
    require(green() > 500, "cockpit displays missing");
    key("f2");
    run(1800);
    require(green() < 500, "view did not change");
    Assets assets(drive);
    FlightCapture probe(machine, assets, true);
    key("f5");
    run(900);
    auto frame = probe.frame();
    require(frame && probe.frames() > 1, "no live F5 frames");
    std::cerr << frame->objects << " draws, " << frame->verified_vertices << " vertices verified\n";
    require(frame->verified_vertices > 200, "too few projected vertices");
    for (auto name : {"F14R09C.3DZ", "F14L09C.3DZ", "F14MNS1H.3DZ", "F14MPS1H.3DZ", "F14LT103.3DZ",
                      "F14RT103.3DZ", "SDWNDR3.3DZ", "SPARROW3.3DZ", "FUELTANK.3DZ"})
        require(frame->models.contains(name), name);
    require(frame->background.size() == 320 * 170 && frame->after.size() == 320 * 170 &&
                frame->after != frame->background,
            "missing model coverage");
    require(frame->verified_samples > 10000 && !frame->terrain_faces, "cloud pass missing");
    {
        TerrainTestCamera low(machine);
        run(700);
        frame = probe.frame();
        require(frame && frame->verified_samples > 10000, "missing low-altitude sky");
        std::cerr << frame->terrain_faces << " land faces, " << frame->verified_heights
                  << " heights, " << frame->verified_samples << " sky samples verified\n";
        require(frame->verified_heights == 256 && frame->verified_tiles == 225 &&
                    frame->terrain_faces > 100,
                "missing land");
    }
    // Sample inside the VGA clear and blit as well as between frames.
    // The F5 and F4 status strips are entirely below the scenery.
    machine.key(key_by_name("f4").value(), true);
    auto previous = probe.frames();
    bool interrupted = false;
    for (unsigned i = 0; i < 250; ++i) {
        run(1);
        if (i == 99)
            machine.key(key_by_name("f4").value(), false);
        frame = probe.frame();
        require(frame && !frame->panel && frame->height == 170, "lost external view");
        auto raster = probe.raster();
        interrupted |= raster.pixels != machine.pixels();
        for (unsigned j = 0; j < frame->area(); ++j)
            require(raster.pixels[j] == raster.palette[frame->after[j]], "torn external frame");
    }
    require(interrupted && probe.frames() > previous, "did not cross a VGA update");
    key("f1");
    run(900);
    auto cockpit = [&](const char *name, int height) {
        auto view = probe.frame();
        require(view && view->panel == &assets.cockpits.at(name), name);
        require(view->height == height && view->cx == 160 && view->cy == 56 &&
                    view->window.size() == view->area() && (height == 50 || view->verified_samples),
                "cockpit projection or samples");
        auto count = std::ranges::count(view->window, 1);
        std::cerr << name << " window " << count << " pixels\n";
        require(count > 1000, "empty cockpit mask");
        if (height != 50)
            for (unsigned i = 0; i < view->area(); ++i)
                require(!view->window[i] || view->panel->indices[i] == 0, "window over panel");
    };
    cockpit("CPFTP1.PIC", 150);
    frame = probe.frame();
    std::cerr << frame->hud.strokes.size() << " strokes " << frame->hud.glyphs << " glyphs "
              << frame->hud.sprites << " sprites " << frame->hud_pixels << " HUD pixels "
              << frame->needles.size() << " needles\n";
    require(frame->hud_pixels > 300 && frame->hud.glyphs > 10 && frame->hud.sprites &&
                frame->needles.size() == 4,
            "incomplete pilot instruments");
    auto &attitude = frame->displays.at(Display::attitude);
    require(attitude.pixels.size() == 4345 && attitude.pixels.back().offset / 320 == 191 &&
                attitude.faces.size() == 3 && attitude.marks.glyphs && attitude.rings.size() == 1 &&
                attitude.rings.front().radius == 14 && attitude.rings.front().center.x == 160 &&
                attitude.rings.front().center.y == 166,
            "incomplete attitude display");
    auto &warning = frame->displays.at(Display::warning);
    require(warning.pixels.size() == 1034 && warning.rings.size() == 4 &&
                warning.rings.front().radius == 5 && warning.rings.back().radius == 20 &&
                warning.rings.front().center.y == 170 && warning.marks.strokes.size() >= 322,
            "incomplete warning scope");
    require(!probe.frame()->window[145 * 320 + 160] && probe.frame()->window[60 * 320 + 160] &&
                !probe.frame()->window[60 * 320 + 85],
            "instrument or canopy overlap");
    {
        TerrainTestCamera low(machine);
        run(500);
        cockpit("CPFTP1.PIC", 150);
        require(probe.frame()->terrain_faces > 100, "terrain missing in cockpit");
        require(std::ranges::any_of(probe.frame()->scene.vertices,
                                    [](const DrawVertex &v) { return v.material[2] == 3 + 304; }),
                "missing final sky row in steep turn");
    }
    key("kp4");
    run(650);
    frame = probe.frame();
    require(frame && std::ranges::any_of(
                         frame->hud.strokes,
                         [](const Stroke &s) { return std::abs(s.x1 - s.x0) > 8 && s.y0 != s.y1; }),
            "missing banked HUD lines");
    require(frame->displays.at(Display::attitude).faces.size() == 3, "missing banked display");
    auto &horizon = frame->displays.at(Display::attitude).faces.back().corners;
    require(horizon[2].y != horizon[3].y, "attitude horizon did not bank");
    for (auto weapon : {"1", "2"}) {
        key(weapon);
        run(650);
        frame = probe.frame();
        require(frame && frame->hud_pixels && frame->hud.glyphs > 10, "missing weapon HUD");
    }
    key("numlock");
    auto look = [&](const char *button, const char *name, int height) {
        key(button);
        run(500);
        cockpit(name, height);
    };
    look("kp4", "CPFLT1.PIC", 110);
    look("kp6", "CPFRT1.PIC", 110);
    look("kp1", "CPFBR1.PIC", 162);
    look("kp3", "CPFBL1.PIC", 162);
    look("kp2", "CPFDN1.PIC", 50);
    frame = probe.frame();
    auto &lower = frame->displays.at(Display::attitude);
    require(lower.pixels.size() == 4561 && lower.pixels.back().offset / 320 == 83 &&
                lower.rings.size() == 1 && lower.rings.front().center.y == 55,
            "misplaced lower attitude display");
    auto &nav = frame->displays.at(Display::navigation);
    require(nav.pixels.size() == 4870 && nav.marks.glyphs >= 30 && nav.marks.strokes.size() > 250 &&
                frame->displays.at(Display::warning).rings.at(0).center.y == 59,
            "missing compass or lower warning scope");
    look("kp5", "CPFTP1.PIC", 150);
    look("'", "CPBTP1.PIC", 139);
    look("kp4", "CPBLT1.PIC", 110);
    look("kp6", "CPBRT1.PIC", 110);
    look("kp1", "CPBBL1.PIC", 140);
    look("kp3", "CPBBR1.PIC", 140);
    key("kp2");
    run(500);
    frame = probe.frame();
    require(frame && frame->panel == &assets.cockpits.at("CPBDN1.PIC") &&
                std::ranges::count(frame->window, 1) == 0 && frame->displays.size() == 1,
            "stale geometry on tactical panel");
    auto &tactical = frame->displays.at(Display::tactical);
    require(
        tactical.pixels.size() == 11286 &&
            std::ranges::any_of(tactical.marks.strokes, [](const Stroke &s) { return s.bitmap; }),
        "missing tactical contacts");
    look("kp5", "CPBTP1.PIC", 139);
    auto &radar = probe.frame()->displays.at(Display::radar);
    require(probe.frame()->displays.size() == 1 && radar.pixels.size() == 4337 &&
                radar.rings.size() == 1 && radar.rings.front().radius == 10,
            "missing rear radar or stale pilot display");
    key("f6");
    run(500);
    frame = probe.frame();
    require(frame && !frame->panel && frame->height == 199 && frame->cy == 100,
            "full motion view missing");
}
} // namespace

int main(int argc, char **argv) try {
    require(argc == 3, "expected --probe FILE or --steam DIR");
    if (std::string_view(argv[1]) == "--steam")
        test_steam(argv[2]);
    else {
        test_pacing();
        test_dos(argv[2]);
        test_sound();
    }
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
