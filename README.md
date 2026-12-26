<!--
SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
SPDX-License-Identifier: GPL-3.0-or-later
-->

# Fleet Defender Gold for Linux

Run the Steam edition from the checkout with Nix.

```sh
nix run .
```

The port looks in `~/games/SteamLibrary/steamapps/common/Fleet Defender`.
To use another installation, pass the directory containing both `F14GOLD`
and `CD`.

```sh
nix run . -- --skip-intro "/path/to/Fleet Defender"
```

Press **Esc** during the intro to reach the menu. Choose **Scramble**
(**S**), then **Take Off** (**T**) to fly with the default settings.
**F2** changes the view. **Alt+Enter** toggles fullscreen.

Use `--fullscreen` to start fullscreen, `--mute` for silent playback, and
`--help` for all options. The resizable window corrects the VGA picture
to 4:3 by default. Use `--square-pixels` for 16:10.

Game files are read at runtime and stay outside the Nix store. Saves and
files opened for writing go to `$XDG_STATE_HOME/fleet-defender-port`
(default `~/.local/state/fleet-defender-port`). Those copies take precedence
over the Steam originals. Use `--state-dir DIR` with a fresh directory
to start a separate profile.

## What runs

The Linux executable uses the real-mode runtime adapted from the
JetFighter port. Unicorn runs the original x86 instructions. The host
implements the DOS and BIOS services, expanded memory, VGA, timers,
keyboard, mouse and sound hardware used by the game. SDL3 handles the
window, input and audio. No external DOSBox installation is needed.

`F14.COM` starts in `C:\F14GOLD`, with the CD mounted read-only as
`D:` (label `FD`). It calls `PLAYFLC.EXE` for the movie, `F.EXE` for
the menus and `F14.EXE` for the simulator. The original software
renderer supplies the default display. OpenGL is available for cockpit
and external views and in a standalone asset viewer.

The tested path on x86-64 Linux covers the intro, menus, Scramble,
cockpit and view changes. Campaigns, full missions and physical joystick
calibration remain unverified. Sound support targets the Steam edition's
AdLib and 8-bit Sound Blaster driver. The Windows multimedia extras are
outside this runtime.

## Fly with OpenGL

Start the experimental OpenGL 3.3 renderer, select Scramble (**S**) and
Take Off (**T**), then press **F5** for the external chase camera.
**F1** returns to the cockpit.

```sh
nix run . -- --opengl --skip-intro
```

Interactive OpenGL uses `--cycles max` by default. It adjusts the
emulated CPU budget during flight to approach the simulator's normal
30 updates per second. It keeps timers and audio on the original clock.
Different CPU speeds can change when controls take effect. For repeatable
replays use a fixed speed such as `--cycles 18000`, the default for
headless runs and the software renderer.

Use `--stats` to see completed scenes per simulated second and the
percentages of that time spent running the guest and presenting frames.
If they total over 100%, the host is falling behind. In headless OpenGL
runs this also exercises presentation between screenshots.

```sh
nix run . -- --opengl --headless --skip-intro --state-dir "$(mktemp -d)" \
  --key 1600:s --key 2800:t --key 11200:f5 --run-ms 20000 --cycles max --stats
```

Press **'** (apostrophe) to switch between pilot and radar intercept
officer. With **Num Lock** enabled in the game, use keypad **4** and
**6** to look left and right, **1** and **3** to look back, **2** to
look down and **5** to face forward. If those keys steer the jet,
toggle **Num Lock** once. Scripted runs accept `--key 11000:numlock`.

OpenGL draws clouds, water, textured terrain and 3DZ models at window
resolution using the simulator's camera, draw order and palette.
Clouds and water use bilinear filtering on the original animated
texture page. The host keeps the previous view visible until the
simulator finishes copying the next frame to VGA.
Cockpit views use the original indexed panel art and window masks.
In the forward pilot view, OpenGL draws the HUD lines and four gauge
needles at window resolution. Labels and the flight-path marker use
the game's bitmap fonts and sprite. Bank the jet with keypad **4** or
**6** and press **1** or **2** to see the weapon displays.
The pilot's central attitude display draws its moving horizon, pitch
ladder and steering marks in OpenGL in both forward and downward views.

The pilot's warning scope uses smooth range rings. Look down to see the
navigation display with its rotating compass, waypoint, airspeed and Mach
readouts. Switch to the rear seat for the forward radar display and
look down for the tactical display. OpenGL draws the tracking marks
and contact symbols using the game's current positions and palette.

Scramble starts above the clouds, where the game skips the ground mesh.
The DOS renderer still supplies instrument backgrounds, warning lights,
rotated HUD views, sky gradient, status messages and software effects.
Both paths still incur the CPU cost of the DOS renderer.

To reproduce the chase view without a visible window, run

```sh
nix run . -- --opengl --headless --skip-intro --state-dir "$(mktemp -d)" \
  --key 1600:s --key 2800:t --key 11900:f5 \
  --screenshot 13000:/tmp/f14-chase.png --run-ms 13000
```

With `--opengl`, screenshots capture the presented framebuffer, 960×720
by default in headless mode. Omit `--opengl` and change the output path
to compare against the original 320×200 VGA frame. Headless OpenGL
requires SDL's offscreen driver and a working EGL implementation.

## Inspect models, terrain and cockpits in OpenGL

Open the assembled Tomcat, select a single model, list assets or validate
the models, worlds, cockpit pictures and textures without opening a window.

```sh
nix run .#viewer
nix run .#viewer -- --model MIG23EX
nix run .#viewer -- --world USAN01
nix run .#viewer -- --cockpit CPFTP1
nix run .#viewer -- --list
nix run .#viewer -- --check
SDL_VIDEO_DRIVER=offscreen nix run .#viewer -- --screenshot /tmp/f14.png
```

The viewer accepts the same optional Steam directory as the game. It
requires OpenGL 3.3 core for drawing. Drag with the left mouse button to
orbit and scroll to zoom. Use **Left** and **Right** to browse, **Space**
to sweep the assembled Tomcat's wings, **T** to toggle textures, **W** for
wireframe, **R** to reset the view and **Esc** to exit.

In cockpit mode **Left** and **Right** browse the panel and instrument
pictures. The viewer uses each file's palette. Windows, instruments and
indices without a palette entry can appear black in this static preview.

In world mode the viewer starts at the highest point in the theatre.
Use **WASD** to move across the map one tile at a time, **F** for
wireframe and **Left** or **Right** to switch theatres. The 16×16 tile
preview shows the base terrain with a solid sea and the WLD palette.

The model preview uses a fixed loadout and the palettes embedded in the PCX
files. Single files are shown with zeroed animation state. Some are parts
of larger objects or only visible under specific flight conditions.
The [rendering notes](docs/rendering.md) cover the model format, world
files, guest addresses and comparison with the simulator.

## Build and test

`nix flake check` builds the port and runs the standalone tests, including
a small DOS program assembled with NASM, malformed asset checks and an
offscreen OpenGL pixel test. To include the local Steam integration tests,
use the development shell.

```sh
nix develop
cmake -S . -B build \
  -DFD_GAME_DIR="$HOME/games/SteamLibrary/steamapps/common/Fleet Defender"
cmake --build build -j
ctest --test-dir build --output-on-failure
```

The flight test uses a temporary state directory. It checks audio,
clicks Scramble, takes off, changes views and compares native surface
ordering, transforms and projection with the simulator in F5. A test-only
camera position below the clouds checks the terrain grid, cloud and
water samples and land draws in F5 and F1. The test compares HUD pixels
with the simulator during a bank and weapon changes. It also checks
the horizon tilt, both attitude display positions, cockpit masks,
navigation colors, radar rings and tactical contacts.
The asset test decodes all cockpit pictures and builds a draw list for
every model and world. To inspect the VGA output of a similar flight,
capture a frame after 12 emulated seconds.

```sh
nix run . -- --headless --skip-intro --state-dir "$(mktemp -d)" \
  --key 1600:s --key 2800:t --screenshot 12000:/tmp/cockpit.png --run-ms 12000
```

## Licensing

The port is distributed under GPL-3.0-or-later. See [LICENSE](LICENSE).
The [bitmap font](third_party/font8x8/README.md) and
[Nuked OPL3](third_party/nuked-opl3/README.md) retain their own notices.
The original game is supplied separately by the player.
