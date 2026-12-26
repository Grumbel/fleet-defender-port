// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "hud.hpp"
#include "machine.hpp"
#include "scene.hpp"

namespace fd {
// A completed flight view. The VGA rasterizer still runs, supplying both
// a fallback image and an independent reference for the native draws.
struct FlightFrame {
    static constexpr int width = 320;
    int height = 0, cx = 0, cy = 0;
    const Picture *panel = nullptr;
    std::vector<std::uint8_t> window;
    unsigned area() const { return width * height; }
    Scene scene;
    Hud hud;
    std::map<Display, InstrumentDisplay> displays;
    std::vector<Needle> needles;
    unsigned hud_pixels = 0;
    std::vector<std::uint8_t> background, after;
    unsigned sky_page = 0;
    std::vector<std::uint8_t> sky_texels, sky_maps, software;
    std::array<std::uint8_t, 256> tint{};
    std::set<std::string> models;
    float near_plane = 0;
    unsigned terrain_faces = 0, verified_heights = 0, verified_tiles = 0, verified_samples = 0;
    unsigned serial = 0, objects = 0, verified_vertices = 0;
};

class FlightCapture {
  public:
    FlightCapture(Machine &machine, const Assets &assets, bool verify = false);
    ~FlightCapture();
    FlightCapture(const FlightCapture &) = delete;
    FlightCapture &operator=(const FlightCapture &) = delete;

    const FlightFrame *frame() const;
    struct Raster {
        std::vector<std::uint32_t> pixels;
        std::array<std::uint32_t, 256> palette;
    };
    Raster raster() const;
    unsigned frames() const { return completed; }

  private:
    struct Instance {
        const Model *model = nullptr;
        unsigned object = 0, cache = 0;
        State state{};
        std::array<std::uint16_t, 256> colors{};
        std::vector<std::uint8_t> order;
        std::vector<Vec3> positions;
        std::vector<std::array<std::int32_t, 3>> camera;
        int cx = 0, cy = 0;
        bool textured = false, masked = false;
    };
    struct SkyRow {
        int u, v, du, dv;
        unsigned quadrant, columns;
        bool doubled;
    };
    // The guest samples from center - radius through center + radius,
    // inclusive. In steep turns the radius reaches the center row.
    static constexpr unsigned sky_center = 152;
    static constexpr unsigned sky_height = 2 * sky_center + 1;
    std::map<unsigned, SkyRow> rows;
    unsigned pitch = 0;
    const World *world = nullptr;
    std::set<unsigned> checked_pages;
    Machine &machine;
    const Assets &assets;
    bool verify, active = false;
    Hud *overlay = nullptr;
    struct Screen {
        explicit Screen(Display id) : id(id) {}
        Display id;
        InstrumentDisplay display;
        std::vector<std::uint8_t> base, expected, translation;
        std::uint8_t clear = 0;
        bool finished = false, solid_ring = false;
    };
    std::map<Display, Screen> screens;
    Screen *screen = nullptr;
    unsigned buffer = 0, completed = 0;
    std::vector<uc_hook> hooks;
    FlightFrame pending, displayed;
    std::optional<Raster> held;
    Instance parent;
    std::map<unsigned, Instance> children;

    static void callback(uc_engine *, std::uint64_t, std::uint32_t, void *);
    void observe(unsigned pc);
    void start_camera(unsigned ds);
    void copy_mask();
    void capture_stroke(bool point);
    void capture_bitmap(unsigned ds, bool text);
    void finish_hud();
    void begin_display(Display id);
    void finish_display();
    void capture_ring(unsigned ds, unsigned pc);
    void capture_compass(unsigned ds, unsigned pc);
    void capture_symbol();
    void capture_attitude(unsigned ds, unsigned pc);
    void sky_row(unsigned ds, bool doubled);
    void project_sky(unsigned ds);
    void terrain_grid(unsigned ds);
    void terrain_face(unsigned ds);
    void track_changes(bool software);
    void begin_object(unsigned ds, unsigned context, bool nested);
    void end_object(unsigned context, bool nested);
    void submit(const Instance &instance);
    void check_vertices(const Instance &instance);
};
} // namespace fd
