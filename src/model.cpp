// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "model.hpp"
#include <algorithm>
#include <stdexcept>

namespace fd {
namespace {
using Bytes = std::span<const std::uint8_t>;

void require(bool valid, const char *why) {
    if (!valid)
        throw std::runtime_error(why);
}

struct Reader {
    Bytes data;
    std::size_t pos = 0;
    std::uint8_t byte() {
        require(pos < data.size(), "unexpected end of asset");
        return data[pos++];
    }
    std::uint16_t word() {
        unsigned low = byte();
        return low | (byte() << 8);
    }
    std::int32_t integer() {
        unsigned low = word();
        return low | (unsigned(word()) << 16);
    }
    Coord coord() { return {std::int16_t(word()), std::int16_t(word()), std::int16_t(word())}; }
};

std::vector<Command> commands(Bytes bytes, unsigned vertices) {
    Reader in{bytes};
    std::vector<Command> result;
    for (;;) {
        auto op = in.byte();
        if (op == 0xff)
            break;
        Command cmd;
        if (op & 0x80) {
            cmd.slot = op & 0x7f;
            cmd.expected = in.byte();
            op = in.byte();
        }
        require(op <= 6, "unknown 3DZ command");
        cmd.op = Op(op);
        unsigned count = cmd.op == Op::line ? 2 : 1;
        if (cmd.op == Op::attachment)
            cmd.attachment = in.byte();
        if (cmd.op >= Op::flat) {
            count = in.byte();
            require(count >= 3, "degenerate 3DZ polygon");
        }
        for (unsigned i = 0; i < count; ++i) {
            Corner c{in.byte()};
            require(c.vertex < vertices, "invalid 3DZ vertex index");
            if (cmd.op == Op::shaded)
                c.color = in.byte();
            if (cmd.op >= Op::textured) {
                c.u = in.byte();
                c.v = in.byte();
            }
            cmd.corners.push_back(c);
        }
        if (cmd.op >= Op::textured)
            cmd.bias = std::int8_t(in.byte());
        if (cmd.op != Op::shaded && cmd.op != Op::attachment)
            cmd.color = in.byte();
        result.push_back(std::move(cmd));
    }
    require(in.pos == bytes.size(), "trailing bytes in 3DZ command stream");
    return result;
}
} // namespace

Model decode_3dz(Bytes data) {
    require(data.size() <= 65536, "3DZ exceeds one segment");
    Reader in{data};
    Model model;
    model.radius = in.word();
    bool ended = false;
    for (int i = 0; i < 14; ++i) {
        char c = char(in.byte());
        ended |= !c;
        if (!ended)
            model.texture += c;
    }
    const unsigned groups = in.word(), vertices = in.word(), nodes = in.word();
    require(groups && groups <= 16 && vertices <= 256 && nodes && nodes <= 255,
            "invalid 3DZ counts");
    for (unsigned i = 1; i < groups; ++i) {
        Joint joint{in.byte(), in.byte(), in.coord()};
        require(joint.axis < 3, "invalid 3DZ rotation axis");
        model.joints.push_back(joint);
    }
    model.nodes.resize(nodes);
    for (Node &node : model.nodes) {
        node.normal = in.coord();
        node.constant = in.integer();
        unsigned flags = in.word();
        node.group = flags & 0x7fff;
        node.two_sided = flags & 0x8000;
        require(node.group < groups, "invalid 3DZ plane group");
    }
    model.root = in.word();
    for (Node &node : model.nodes)
        node.child = {in.byte(), in.byte()};

    std::vector<bool> visited(nodes);
    auto visit = [&](auto &self, unsigned id) -> void {
        require(id < nodes && !visited[id], "invalid 3DZ sorting tree");
        visited[id] = true;
        for (auto child : model.nodes[id].child)
            if (child != 255)
                self(self, child);
    };
    visit(visit, model.root);
    require(std::ranges::all_of(visited, [](bool v) { return v; }), "unreachable 3DZ node");

    for (unsigned i = 0; i < vertices; ++i) {
        auto xyz = in.coord();
        unsigned flags = in.word();
        require((flags & 15) < groups && (flags >> 4) <= State{}.size() - 3,
                "invalid 3DZ vertex flags");
        model.vertices.push_back({xyz, std::uint8_t(flags & 15), std::uint16_t(flags >> 4)});
    }
    std::vector<std::size_t> offsets;
    for (unsigned i = 0; i < nodes; ++i)
        offsets.push_back(in.word());
    offsets.push_back(data.size());
    require(offsets.front() == in.pos && std::ranges::is_sorted(offsets), "bad 3DZ stream offsets");
    for (unsigned i = 0; i < nodes; ++i)
        model.nodes[i].commands =
            commands(data.subspan(offsets[i], offsets[i + 1] - offsets[i]), vertices);
    return model;
}

std::vector<std::uint8_t> Model::draw_order(std::span<const Coord> eyes, unsigned scale) const {
    require(eyes.size() == joints.size() + 1 && scale < 32, "invalid 3DZ viewpoint");
    std::vector<std::uint8_t> order;
    auto visit = [&](auto &self, unsigned id) -> void {
        if (id == 255)
            return;
        const Node &node = nodes[id];
        std::uint32_t dot = 0;
        for (int k = 0; k < 3; ++k)
            dot += eyes[node.group][k] * node.normal[k];
        // The guest special-cases 1 as full scale, otherwise shifts the plane constant.
        auto constant = node.constant >> (scale == 1 ? 0 : scale);
        bool front = std::int32_t(dot) >= -std::int64_t(constant);
        self(self, node.child[front]);
        if (front || node.two_sided)
            order.push_back(id);
        self(self, node.child[!front]);
    };
    visit(visit, root);
    return order;
}

Texture decode_pcx(Bytes data) {
    require(data.size() >= 128 + 769 && data[0] == 10 && data[1] == 5 && data[2] == 1 &&
                data[3] == 8 && data[65] == 1 && data[data.size() - 769] == 12,
            "expected indexed RLE PCX");
    Reader header{data, 4};
    require(header.word() == 0 && header.word() == 0 && header.word() == 255 &&
                Reader{data, 66}.word() == 256,
            "expected 256-wide PCX page");
    Texture page;
    page.height = header.word() + 1;
    require(page.height <= 256, "oversized PCX page");
    Reader in{data.first(data.size() - 769), 128};
    while (page.indices.size() < page.height * 256) {
        auto value = in.byte();
        unsigned count = 1;
        if (value >= 0xc0) {
            count = value & 63;
            value = in.byte();
        }
        require(count && count <= 256 - page.indices.size() % 256, "bad PCX run");
        page.indices.insert(page.indices.end(), count, value);
    }
    std::ranges::copy(data.last(768), page.palette.begin());
    return page;
}
} // namespace fd
