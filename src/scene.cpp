// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "scene.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <numbers>

namespace fd {
Assets::Assets(const Drive &drive) {
    for (auto &file : drive.list("*.3DZ")) {
        try {
            auto bytes = drive.load(file.name);
            auto &model = models.emplace(file.name, decode_3dz(bytes)).first->second;
            std::array<std::uint8_t, header_size> header;
            std::copy_n(bytes.begin(), header.size(), header.begin());
            images.emplace(header, Image{file.name, std::move(bytes)});
            if (!model.texture.empty() && !pages.contains(model.texture)) {
                pages.emplace(model.texture, textures.size());
                textures.push_back(decode_pcx(drive.load(model.texture)));
            }
        } catch (const std::exception &error) {
            throw std::runtime_error(file.name + ": " + error.what());
        }
    }
    if (models.empty() || textures.empty())
        throw std::runtime_error("missing models or textures in F14GOLD");
    cloud_page = textures.size();
    textures.push_back(decode_pcx(drive.load("CLDWTR5.PCX")));
    if (textures.back().height != 256)
        throw std::runtime_error("expected a 256x256 cloud and water page");
    for (auto &file : drive.list("CP*.PIC")) {
        try {
            cockpits.emplace(file.name, decode_cockpit(drive.load(file.name)));
        } catch (const std::exception &error) {
            throw std::runtime_error(file.name + ": " + error.what());
        }
    }
    for (auto &file : drive.list("*.WLD")) {
        try {
            worlds.emplace(file.name, decode_world(drive.load(file.name), textures));
        } catch (const std::exception &error) {
            throw std::runtime_error(file.name + ": " + error.what());
        }
    }
}

void Scene::append(const Command &cmd, std::span<const Vec3> positions, unsigned page,
                   bool textured, bool masked, std::optional<std::uint16_t> colors) {
    if (cmd.op == Op::masked && (!textured || !masked))
        return;
    float mode = 0, bias = cmd.bias;
    auto color = cmd.color;
    if (textured && cmd.op >= Op::textured)
        mode = cmd.op == Op::masked ? 2 : 1;
    else if (colors && cmd.op != Op::shaded) {
        color = std::uint8_t(*colors);
        auto high = *colors >> 8;
        if (high == 0xfa)
            mode = -1; // translate the pixel already under the polygon
        else if (high != 0xff && high != color) {
            mode = -2; // alternating pair
            bias = high;
        }
    }
    batches.push_back({unsigned(vertices.size()), unsigned(cmd.corners.size()), mode == -1});
    for (auto &corner : cmd.corners) {
        auto index = cmd.op == Op::shaded ? corner.color : color;
        vertices.push_back({positions[corner.vertex],
                            {float(corner.u), float(corner.v), float(index)},
                            {float(page), bias, mode}});
    }
}

void Assets::describe() const {
    unsigned vertices = 0, nodes = 0;
    std::array<unsigned, 7> counts{};
    for (auto &[name, m] : models) {
        vertices += m.vertices.size();
        nodes += m.nodes.size();
        for (auto &node : m.nodes)
            for (auto &cmd : node.commands)
                ++counts[unsigned(cmd.op)];
    }
    std::cout << models.size() << " models, " << pages.size() << " model textures, " << vertices
              << " vertices, " << nodes << " nodes\n";
    std::cout << cockpits.size() << " cockpit and instrument pictures\n";
    std::cout << worlds.size() << " worlds, " << worlds.size() * World::atlas_count
              << " terrain pages, 1 cloud and water page\n";
    for (unsigned i = 0; i < counts.size(); ++i)
        std::cout << "op " << i << "  " << counts[i] << '\n';
}

std::array<Vec3, 3> View::basis() const {
    float c = std::cos(heading), s = std::sin(heading), u = std::cos(elevation),
          v = std::sin(elevation);
    return {Vec3{c, 0, -s}, Vec3{-s * v, u, -c * v}, Vec3{s * u, v, c * u}};
}

namespace {
Vec3 rotate(Vec3 v, unsigned axis, float angle) {
    // Heading rotates z into x, pitch y into z, roll x into y.
    constexpr int first[] = {2, 1, 0};
    int a = first[axis], b = (a + 1) % 3;
    float c = std::cos(angle), s = std::sin(angle), x = v[a];
    v[a] = c * x - s * v[b];
    v[b] = s * x + c * v[b];
    return v;
}

Vec3 position(const Model &model, const Vertex &vertex, const State &state) {
    Vec3 v;
    for (int k = 0; k < 3; ++k)
        v[k] = vertex.position[k] + (vertex.displacement ? state[vertex.displacement + k] : 0);
    if (vertex.group) {
        auto &joint = model.joints[vertex.group - 1];
        v = rotate(v, joint.axis, state[joint.slot] * std::numbers::pi_v<float> / 32768);
        for (int k = 0; k < 3; ++k)
            v[k] += joint.origin[k];
    }
    return v;
}

std::vector<Coord> viewpoints(const Model &model, Vec3 eye, const State &state) {
    std::vector<Coord> result;
    auto append = [&](Vec3 v) {
        Coord local;
        for (int k = 0; k < 3; ++k)
            local[k] = std::int16_t(std::round(std::clamp(v[k], -32768.f, 32767.f)));
        result.push_back(local);
    };
    append(eye);
    for (auto &joint : model.joints) {
        Vec3 v = eye;
        for (int k = 0; k < 3; ++k)
            v[k] -= joint.origin[k];
        append(rotate(v, joint.axis, -state[joint.slot] * std::numbers::pi_v<float> / 32768));
    }
    return result;
}

// A static loadout for inspecting the articulated Tomcat. Runtime slots can
// point at different stores, or at nothing, depending on the mission.
const std::map<unsigned, std::string> stores{
    {1, "SDWNDR3.3DZ"},  {2, "SDWNDR3.3DZ"},   {3, "SDWNDR3.3DZ"},   {4, "SDWNDR3.3DZ"},
    {5, "FUELTANK.3DZ"}, {6, "FUELTANK.3DZ"},  {7, "SPARROW3.3DZ"},  {8, "SPARROW3.3DZ"},
    {9, "SPARROW3.3DZ"}, {10, "SPARROW3.3DZ"}, {13, "F14LT103.3DZ"}, {14, "F14RT103.3DZ"}};

struct Builder {
    const Assets &assets;
    const View &view;
    float radius;
    Scene scene;

    void submit(const Model &model, Vec3 origin, const State &state, bool assembled) {
        Vec3 eye = view.basis()[2];
        for (int k = 0; k < 3; ++k)
            eye[k] = eye[k] * radius * 3.f - origin[k];
        auto page = model.texture.empty() ? 0u : assets.pages.at(model.texture);
        std::vector<Vec3> positions;
        for (auto &vertex : model.vertices) {
            auto v = position(model, vertex, state);
            for (int k = 0; k < 3; ++k)
                v[k] += origin[k];
            positions.push_back(v);
        }
        auto scaled = positions;
        for (auto &point : scaled)
            for (float &value : point)
                value /= radius;
        for (auto id : model.draw_order(viewpoints(model, eye, state))) {
            for (auto &cmd : model.nodes[id].commands) {
                if (!cmd.enabled(state))
                    continue;
                if (cmd.op == Op::attachment) {
                    if (assembled && stores.contains(cmd.attachment))
                        submit(assets.models.at(stores.at(cmd.attachment)),
                               positions[cmd.corners[0].vertex], {}, false);
                    continue;
                }
                scene.append(cmd, scaled, page, view.textured);
            }
        }
    }
};
} // namespace

// Show the base mesh at the game's horizontal and vertical scales. A
// solid sea lies under coastal tiles with transparent texels.
Scene survey(const World &world, int x, int y, bool textured) {
    Scene scene;
    constexpr int half = 8;
    auto vertex = [&](int i, int j, int h) -> Vec3 {
        return {float(i) / 11, h / (1024.f * 11), float(j) / 11};
    };
    for (int j = -half; j < half; ++j)
        for (int i = -half; i < half; ++i) {
            auto id = world.tile(x + i, y + j);
            int u = (id % 4) * 64, v = ((id / 4) % 4) * 64;
            std::array<Vec3, 4> points;
            for (int k = 0; k < 4; ++k) {
                int a = i + (k == 1 || k == 2), b = j + (k >= 2);
                points[k] = vertex(a, b, world.height(x + a, y + b));
            }
            Command cmd{};
            cmd.corners = {{0, 0, std::uint8_t(u), std::uint8_t(v)},
                           {1, 0, std::uint8_t(u + 63), std::uint8_t(v)},
                           {2, 0, std::uint8_t(u + 63), std::uint8_t(v + 63)},
                           {3, 0, std::uint8_t(u), std::uint8_t(v + 63)}};
            cmd.op = Op::flat;
            cmd.color = 250;
            scene.append(cmd, points, world.first_page, false);
            if (id != 255) {
                cmd.op = textured ? Op::masked : Op::flat;
                cmd.color = 107;
                scene.append(cmd, points, world.first_page + id / 16, textured);
            }
        }
    return scene;
}

Scene make_scene(const Assets &assets, const std::string &name, const View &view) {
    if (name == "F14") {
        Builder builder{assets, view, 385, {}};
        for (auto part : {"F14L09C.3DZ", "F14MNS1H.3DZ", "F14MPS1H.3DZ", "F14R09C.3DZ"}) {
            State state{};
            state[14] = std::int16_t(view.sweep * (part[3] == 'L' ? 1 : -1) * 65536 / 360);
            builder.submit(assets.models.at(part), {}, state, true);
        }
        return std::move(builder.scene);
    }
    const auto &model = assets.models.at(name);
    // The guest radius is for culling the complete object. Fit individual
    // parts (often far from the origin) to their own rest-pose bounds.
    Vec3 center{};
    float radius = 1;
    if (!model.vertices.empty()) {
        auto lo = position(model, model.vertices.front(), {});
        auto hi = lo;
        for (auto &vertex : model.vertices) {
            Vec3 v = position(model, vertex, {});
            for (int k = 0; k < 3; ++k) {
                lo[k] = std::min(lo[k], v[k]);
                hi[k] = std::max(hi[k], v[k]);
            }
        }
        for (int k = 0; k < 3; ++k)
            center[k] = -(lo[k] + hi[k]) / 2;
        for (auto &vertex : model.vertices) {
            Vec3 v = position(model, vertex, {});
            radius =
                std::max(radius, std::hypot(v[0] + center[0], v[1] + center[1], v[2] + center[2]));
        }
    }
    Builder builder{assets, view, radius, {}};
    builder.submit(model, center, {}, false);
    return std::move(builder.scene);
}
} // namespace fd
