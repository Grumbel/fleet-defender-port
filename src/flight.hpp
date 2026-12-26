// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "machine.hpp"
#include "scene.hpp"

namespace fd {
// A completed external view. The VGA rasterizer still runs, supplying both
// the scenery and an independent projection reference for the 3DZ models.
struct FlightFrame {
    static constexpr int width = 320, height = 170;
    Scene scene;
    std::vector<std::uint8_t> background, after;
    std::array<std::uint8_t, 256> tint{};
    std::set<std::string> models;
    float near_plane = 0;
    unsigned serial = 0, objects = 0, verified_vertices = 0;
};

class FlightCapture {
  public:
    FlightCapture(Machine &machine, const Assets &assets, bool verify = false);
    ~FlightCapture();
    FlightCapture(const FlightCapture &) = delete;
    FlightCapture &operator=(const FlightCapture &) = delete;

    const FlightFrame *frame() const;
    std::array<std::uint32_t, 256> palette() const { return machine.vga_.palette(); }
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
    Machine &machine;
    const Assets &assets;
    bool verify, active = false;
    unsigned buffer = 0, completed = 0;
    std::vector<uc_hook> hooks;
    FlightFrame pending, displayed;
    Instance parent;
    std::map<unsigned, Instance> children;

    static void callback(uc_engine *, std::uint64_t, std::uint32_t, void *);
    void observe(unsigned pc);
    void begin_object(unsigned ds, unsigned context, bool nested);
    void end_object(unsigned context, bool nested);
    void submit(const Instance &instance);
    void check_vertices(const Instance &instance);
};
} // namespace fd
