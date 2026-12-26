// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "renderer.hpp"
#include "flight.hpp"
#include "png.hpp"
#define GL_GLEXT_PROTOTYPES
#include <GL/glcorearb.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>

namespace fd {
namespace {
const char *vertex_shader = R"(#version 330 core
layout(location=0) in vec3 position;
layout(location=1) in vec3 attributes;
layout(location=2) in vec3 material;
layout(location=3) in vec2 skyStep;
uniform mat3 basis;
uniform float nearPlane;
uniform vec2 scale;
uniform bool composite;
out vec3 uvColor;
out vec2 stepUV;
out vec3 screen;
out float fourthEdge;
flat out ivec3 surface;
void main() {
    if (composite) {
        vec2 uv = vec2(gl_VertexID == 1 ? 2 : 0, gl_VertexID == 2 ? 2 : 0);
        gl_Position = vec4(uv*2.0-1.0, 0.0, 1.0);
        uvColor = vec3(uv, 0);
        return;
    }
    if (material.z <= -3.0) {
        fourthEdge = position.z;
        screen = vec3(position.xy / vec2(320,200), 1);
        gl_Position = vec4(screen.xy * vec2(2,-2) + vec2(-1,1), 0, 1);
    } else if (nearPlane > 0.0) {
        gl_Position = vec4(position.xy, position.z - 2.0 * nearPlane, position.z);
        screen = gl_Position.xyw;
    } else {
        vec3 p = position * basis;
        float depth = 3.0 - p.z;
        gl_Position = vec4(p.xy * scale, 1.02 * depth - 0.202, depth);
    }
    uvColor = attributes;
    stepUV = skyStep;
    surface = ivec3(material);
}
)";

const char *fragment_shader = R"(#version 330 core
uniform usampler2DArray pages;
uniform usampler2D skyMaps;
uniform sampler2D palettes;
uniform sampler2D raster;
uniform sampler2D geometry;
uniform sampler2D underlay;
uniform float nearPlane;
uniform int paletteRow;
uniform bool composite;
in vec3 uvColor;
in vec2 stepUV;
in vec3 screen;
in float fourthEdge;
flat in ivec3 surface;
out vec4 color;

// RGBA16F stores exact signed (index + 1) in red. Zero is
// uncovered. A negative value carries filtered sky RGB while keeping
// the nearest palette entry available to the canopy translation.
int lookup(float tag, vec4 base) {
    return tag == 0.0 ? int(round(255.0 * base.r)) : int(abs(tag)) - 1;
}

int skyIndex(ivec2 uv) {
    uv = (uv & 127) + ivec2(surface.y & 255, surface.y >> 8);
    int index = int(texelFetch(pages, ivec3(uv, surface.x), 0).r);
    return int(texelFetch(skyMaps, ivec2(index, surface.z - 3), 0).r);
}

vec3 skyRGB(ivec2 uv) {
    return texelFetch(palettes, ivec2(skyIndex(uv), paletteRow), 0).rgb;
}

vec4 skySample() {
    // The column step varies between rows. Multiplying here avoids
    // a different affine approximation on each side of the diagonal.
    vec2 uv = uvColor.xy + uvColor.z * stepUV;
    ivec2 p = ivec2(floor(uv - 0.5));
    vec2 t = fract(uv - 0.5);
    vec3 top = mix(skyRGB(p), skyRGB(p + ivec2(1, 0)), t.x);
    vec3 bottom = mix(skyRGB(p + ivec2(0, 1)), skyRGB(p + ivec2(1, 1)), t.x);
    return vec4(-float(skyIndex(ivec2(floor(uv))) + 1), mix(top, bottom, t.y));
}

void main() {
    if (composite) {
        vec4 base = texture(raster, vec2(uvColor.x, 1.0-uvColor.y));
        if (base.a > 0.75 || nearPlane == 0.0)
            color = base;
        else if (base.a > 0.125)
            color = texelFetch(palettes, ivec2(int(round(base.r * 255.0)), paletteRow), 0);
        else {
            vec4 scene = texture(geometry, uvColor.xy);
            color = scene.r < 0.0 ? vec4(scene.gba, 1.0) :
                texelFetch(palettes, ivec2(lookup(scene.r, base), paletteRow), 0);
        }
        return;
    }
    if (surface.z <= -3) {
        float alpha = 1.0;
        if (surface.y == 3) {
            // Each component is positive on the inside of one edge.
            vec4 d = vec4(uvColor, fourthEdge);
            vec4 a = clamp(0.5 + d / max(fwidth(d), vec4(0.0001)), 0.0, 1.0);
            alpha = min(min(a.x, a.y), min(a.z, a.w));
        } else if (surface.y == 2) {
            float d = length(uvColor.xy) - uvColor.z;
            alpha = clamp(0.5 + (0.5 - abs(d)) / max(fwidth(d), 0.0001), 0.0, 1.0);
        } else if (surface.y == 0) {
            // A stroke's local X runs along the segment, Y across it.
            // Bitmap spans keep full coverage. Antialias vector edges
            // over one framebuffer pixel even on non-square displays.
            vec2 edge = abs(uvColor.xy) - vec2(uvColor.z,0);
            vec2 aa = max(fwidth(uvColor.xy),vec2(0.0001));
            vec2 coverage = clamp(0.5 + (0.5 - edge) / aa, 0.0, 1.0);
            alpha = min(coverage.x,coverage.y);
        }
        vec4 mask = texture(raster, screen.xy);
        if (surface.z == -3 && mask.a > 0.125) discard;
        if (surface.z <= -5 && (mask.a < 0.125 || mask.a > 0.375 ||
            int(round(mask.g * 255.0)) != -5 - surface.z)) discard;
        color = vec4(texelFetch(palettes,ivec2(surface.x,paletteRow),0).rgb, alpha);
        return;
    }
    int index = int(round(uvColor.z));
    if (surface.z >= 3) {
        color = skySample();
        return;
    } else if (surface.z > 0) {
        ivec2 uv = ivec2(round(uvColor.xy));
        index = int(texelFetch(pages, ivec3(uv, surface.x), 0).r);
        if (surface.z == 2 && index == 0) discard;
        index = (index + surface.y) & 255;
    } else if (surface.z < 0) {
        // Project into the same lower-left texture coordinates as
        // the canopy snapshot. Mesa can leave gl_FragCoord flipped for
        // the window when the framebuffer object is bound after it.
        vec2 uv = screen.xy / screen.z * 0.5 + 0.5;
        ivec2 pixel = ivec2(vec2(uv.x,1.0-uv.y) * vec2(320,200));
        if (surface.z == -1) {
            vec4 base = texelFetch(raster, pixel, 0);
            ivec2 source = ivec2(uv * vec2(textureSize(underlay, 0)));
            index = lookup(texelFetch(underlay, source, 0).r, base);
            index = int(round(255.0 * texelFetch(palettes, ivec2(index, paletteRow+1), 0).r));
        } else if (((pixel.x + pixel.y) & 1) != 0)
            index = surface.y;
    }
    if (nearPlane > 0.0)
        color = vec4(float(index + 1), 0.0, 0.0, 0.0);
    else
        color = texelFetch(palettes, ivec2(index, surface.x), 0);
}
)";

constexpr float hud_layer = -3, needle_layer = -4, first_display = -5;

// A screen-space quad gives diagonal strokes a constant width in
// original pixels without relying on driver-specific wide GL lines.
void append_stroke(std::vector<DrawVertex> &vertices, const Stroke &stroke, float layer) {
    float dx = stroke.x1 - stroke.x0, dy = stroke.y1 - stroke.y0;
    float length = std::hypot(dx, dy);
    float c = length ? dx / length : 1, s = length ? dy / length : 0;
    float x = (stroke.x0 + stroke.x1 + 1) * 0.5f, y = (stroke.y0 + stroke.y1 + 1) * 0.5f;
    float padding = stroke.bitmap ? 0.5f : 1.5f;
    for (unsigned k : {0, 1, 2, 0, 2, 3}) {
        float along = (k == 1 || k == 2 ? 1 : -1) * (length / 2 + padding);
        float across = k >= 2 ? padding : -padding;
        vertices.push_back({{x + c * along - s * across, y + s * along + c * across, 0},
                            {along, across, length / 2},
                            {float(stroke.color), float(stroke.bitmap), layer}});
    }
}

void append_face(std::vector<DrawVertex> &vertices, const InstrumentDisplay::Quad &face,
                 float layer) {
    // Interpolate signed edge functions over a padded rectangle. This
    // smooths the horizon without a seam between the two triangles.
    auto &p = face.corners;
    int left = p[0].x, right = left, top = p[0].y, bottom = top;
    std::int64_t area = 0;
    for (unsigned i = 0; i < 4; ++i) {
        auto [x, y] = p[i];
        auto next = p[(i + 1) % 4];
        area += std::int64_t(x) * next.y - std::int64_t(y) * next.x;
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
    }
    if (!area)
        return;
    for (unsigned k : {0, 1, 2, 0, 2, 3}) {
        float x = k == 1 || k == 2 ? right + 1 : left - 1;
        float y = k >= 2 ? bottom + 1 : top - 1;
        std::array<float, 4> d;
        for (unsigned i = 0; i < 4; ++i) {
            auto a = p[i], b = p[(i + 1) % 4];
            float cross = (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x);
            d[i] = area > 0 ? cross : -cross;
        }
        vertices.push_back(
            {{x + 0.5f, y + 0.5f, d[3]}, {d[0], d[1], d[2]}, {float(face.color), 3, layer}});
    }
}

void append_display(std::vector<DrawVertex> &vertices, const InstrumentDisplay &display,
                    float layer) {
    for (auto &face : display.faces)
        append_face(vertices, face, layer);
    // Keep the original order when a contact overlaps a range ring.
    unsigned i = 0;
    for (auto [center, radius, color, before, dots] : display.rings) {
        while (i < before)
            append_stroke(vertices, display.marks.strokes[i++], layer);
        i += dots;
        for (unsigned k : {0, 1, 2, 0, 2, 3}) {
            float x = (k == 1 || k == 2 ? 1 : -1) * (radius + 2);
            float y = (k >= 2 ? 1 : -1) * (radius + 2);
            // The point plotter subtracts an eighth of each vertical offset.
            vertices.push_back({{center.x + 0.5f + x, center.y + 0.5f + y * 0.875f, 0},
                                {x, y, float(radius)},
                                {float(color), 2, layer}});
        }
    }
    while (i < display.marks.strokes.size())
        append_stroke(vertices, display.marks.strokes[i++], layer);
}

GLuint compile(GLenum type, const char *source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096]{};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        throw std::runtime_error(log);
    }
    return shader;
}

} // namespace

std::vector<std::uint8_t> read_frame_png(int width, int height) {
    if (width <= 0 || height <= 0)
        throw std::runtime_error("empty OpenGL viewport");
    std::vector<std::uint32_t> pixels(width * height);
    glReadPixels(0, 0, width, height, GL_BGRA, GL_UNSIGNED_BYTE, pixels.data());
    if (glGetError() != GL_NO_ERROR)
        throw std::runtime_error("OpenGL screenshot readback failed");
    for (int y = 0; y < height / 2; ++y)
        std::swap_ranges(pixels.begin() + y * width, pixels.begin() + (y + 1) * width,
                         pixels.begin() + (height - 1 - y) * width);
    return encode_png(width, height, pixels);
}

Renderer::Renderer(std::span<const Texture> pages) : program(glCreateProgram()) {
    for (auto shader :
         {compile(GL_VERTEX_SHADER, vertex_shader), compile(GL_FRAGMENT_SHADER, fragment_shader)}) {
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint ok;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096]{};
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        throw std::runtime_error(log);
    }
    glUseProgram(program);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    static_assert(sizeof(DrawVertex) == 11 * sizeof(float));
    for (unsigned i = 0; i < 3; ++i) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, 3, GL_FLOAT, GL_FALSE, sizeof(DrawVertex),
                              reinterpret_cast<void *>(i * sizeof(Vec3)));
    }

    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(DrawVertex),
                          reinterpret_cast<void *>(offsetof(DrawVertex, sky_step)));

    std::vector<std::uint8_t> indices(65536 * pages.size()), palettes;
    for (unsigned i = 0; i < pages.size(); ++i) {
        auto &page = pages[i];
        if (page.indices.size() > 65536)
            throw std::runtime_error("texture exceeds one 256x256 page");
        std::ranges::copy(page.indices, indices.begin() + 65536 * i);
        palettes.insert(palettes.end(), page.palette.begin(), page.palette.end());
    }
    glGenTextures(std::size(textures), textures);
    auto bind = [&](unsigned unit, GLenum target, const char *name) {
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(target, textures[unit]);
        glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glUniform1i(glGetUniformLocation(program, name), unit);
    };
    bind(0, GL_TEXTURE_2D_ARRAY, "pages");
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_R8UI, 256, 256, pages.size(), 0, GL_RED_INTEGER,
                 GL_UNSIGNED_BYTE, indices.data());
    bind(1, GL_TEXTURE_2D, "palettes");
    palette_row = int(pages.size());
    palettes.resize(768 * (palette_row + 2));
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, 256, palette_row + 2, 0, GL_RGB, GL_UNSIGNED_BYTE,
                 palettes.data());
    glUniform1i(glGetUniformLocation(program, "paletteRow"), palette_row);
    bind(2, GL_TEXTURE_2D, "raster");
    bind(3, GL_TEXTURE_2D, "geometry");
    bind(4, GL_TEXTURE_2D, "underlay");
    bind(5, GL_TEXTURE_2D, "skyMaps");
    glGenFramebuffers(1, &target);
}

Renderer::~Renderer() {
    glDeleteFramebuffers(1, &target);
    glDeleteTextures(std::size(textures), textures);
    glDeleteBuffers(1, &buffer);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
}

void Renderer::draw(const Scene &scene, const View &view, int width, int height) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glClearColor(0.13f, 0.2f, 0.28f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    submit(scene, view, {0, 0, width, height}, 0);
}

void Renderer::present(const FlightFrame *frame, std::span<const std::uint32_t, 256> palette,
                       std::span<std::uint32_t> pixels, int width, int height,
                       const Viewport &viewport) {
    auto [x, y, w, h] = viewport;
    if (w <= 0 || h <= 0)
        return;
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_DITHER);
    glUseProgram(program);
    glBindVertexArray(vao);
    std::vector<DrawVertex> instruments;
    if (frame && width == 320 && height == 200) {
        instruments.reserve(6 * (frame->hud.strokes.size() + frame->needles.size()));
        for (auto &stroke : frame->hud.strokes)
            append_stroke(instruments, stroke, hud_layer);
        // The green byte identifies the display. A polygon extending
        // beyond one bezel must never draw into a neighboring opening.
        unsigned slot = 0;
        for (auto &[id, display] : frame->displays) {
            for (auto [offset, index, background] : display.pixels)
                if (pixels[offset] == palette[index])
                    pixels[offset] = 0x40000000u | (unsigned(background) << 16) | (slot << 8);
            append_display(instruments, display, first_display - slot);
            ++slot;
        }
        for (auto &needle : frame->needles) {
            // If another draw has covered the needle since the dial
            // was copied, keep the complete software result instead.
            if (!std::ranges::all_of(needle.under, [&](auto pixel) {
                    return pixels[pixel.offset] == palette[needle.stroke.color];
                }))
                continue;
            for (auto [offset, color] : needle.under)
                pixels[offset] = 0x80000000u | (unsigned(color) << 16);
            append_stroke(instruments, needle.stroke, needle_layer);
        }
        // Alpha tags the source. Zero selects the projected scene,
        // a quarter selects a masked display, half selects
        // indexed PIC artwork and one retains the VGA
        // overlay, including warning lamps and unsupported HUD modes.
        for (unsigned i = 0; i < pixels.size(); ++i) {
            if (i < frame->after.size() && (!frame->panel || frame->window[i])) {
                if ((frame->software.empty() || !frame->software[i]) &&
                    pixels[i] == palette[frame->after[i]])
                    pixels[i] = std::uint32_t(frame->background[i]) << 16;
            } else if (frame->panel) {
                unsigned index = frame->panel->indices[i];
                if (index && pixels[i] == palette[index])
                    pixels[i] = 0x80000000u | (index << 16);
            }
        }
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, textures[1]);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, palette_row, 256, 1, GL_BGRA, GL_UNSIGNED_BYTE,
                        palette.data());
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, palette_row + 1, 256, 1, GL_RED, GL_UNSIGNED_BYTE,
                        frame->tint.data());
    } else
        frame = nullptr;

    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, textures[2]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_BGRA, GL_UNSIGNED_BYTE,
                 pixels.data());
    // The host refreshes more often than the simulator submits scenes.
    // Filtered sky colors depend on the DAC even for a cached scene.
    if (!frame)
        rendered = 0;
    else if (!frame->serial || frame->serial != rendered || w != target_width ||
             h != target_height ||
             (!frame->sky_maps.empty() && !std::ranges::equal(palette, sky_palette))) {
        if (!frame->sky_maps.empty()) {
            std::ranges::copy(palette, sky_palette.begin());
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D_ARRAY, textures[0]);
            glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, frame->sky_page, 256, 256, 1,
                            GL_RED_INTEGER, GL_UNSIGNED_BYTE, frame->sky_texels.data());
            glActiveTexture(GL_TEXTURE5);
            glBindTexture(GL_TEXTURE_2D, textures[5]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_R8UI, 256, frame->sky_maps.size() / 256, 0,
                         GL_RED_INTEGER, GL_UNSIGNED_BYTE, frame->sky_maps.data());
        }
        for (int i : {3, 4}) {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, textures[i]);
            // The canopy snapshot needs only the signed palette index.
            if (w != target_width || h != target_height)
                glTexImage2D(GL_TEXTURE_2D, 0, i == 3 ? GL_RGBA16F : GL_R16F, w, h, 0, GL_RGBA,
                             GL_HALF_FLOAT, nullptr);
        }
        target_width = w;
        target_height = h;
        glBindFramebuffer(GL_FRAMEBUFFER, target);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[3], 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("incomplete geometry framebuffer");
        // Do not sample the active draw attachment.
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, 0);
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        submit(frame->scene, {}, {0, 0, w, h}, frame->near_plane);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, textures[3]);
        rendered = frame->serial;
    }
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glViewport(x, y, w, h);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glUniform1f(glGetUniformLocation(program, "nearPlane"), frame ? frame->near_plane : 0);
    glUniform1i(glGetUniformLocation(program, "composite"), 1);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    if (!instruments.empty()) {
        glUniform1i(glGetUniformLocation(program, "composite"), 0);
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        glBufferData(GL_ARRAY_BUFFER, sizeof(DrawVertex) * instruments.size(), instruments.data(),
                     GL_STREAM_DRAW);
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glDrawArrays(GL_TRIANGLES, 0, instruments.size());
        glDisable(GL_BLEND);
    }
    if (auto error = glGetError())
        throw std::runtime_error("OpenGL composition failed " + std::to_string(error));
}

void Renderer::submit(const Scene &scene, const View &view, const Viewport &viewport,
                      float near_plane) {
    auto [x, y, width, height] = viewport;
    glUseProgram(program);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, textures[0]);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, textures[1]);
    glViewport(x, y, width, height);
    glUniform1f(glGetUniformLocation(program, "nearPlane"), near_plane);
    glUniform1i(glGetUniformLocation(program, "composite"), 0);
    glPolygonMode(GL_FRONT_AND_BACK, view.wireframe ? GL_LINE : GL_FILL);
    auto basis = view.basis();
    glUniformMatrix3fv(glGetUniformLocation(program, "basis"), 1, GL_FALSE, basis[0].data());
    float scale = 3.1f * view.zoom * std::min(width, height);
    glUniform2f(glGetUniformLocation(program, "scale"), scale / width, scale / height);
    glBufferData(GL_ARRAY_BUFFER, sizeof(DrawVertex) * scene.vertices.size(), scene.vertices.data(),
                 GL_STREAM_DRAW);
    // Keep painter order, batching adjacent fans, lines or points.
    // A tint polygon must see every preceding draw, including other tints.
    std::vector<GLint> first;
    std::vector<GLsizei> counts;
    first.reserve(scene.batches.size());
    counts.reserve(scene.batches.size());
    GLenum primitive = GL_TRIANGLE_FAN;
    auto flush = [&] {
        if (!first.empty()) {
            glMultiDrawArrays(primitive, first.data(), counts.data(), first.size());
            first.clear();
            counts.clear();
        }
    };
    for (auto batch : scene.batches) {
        GLenum next = batch.count == 1 ? GL_POINTS : batch.count == 2 ? GL_LINES : GL_TRIANGLE_FAN;
        if (next != primitive || batch.tint)
            flush();
        primitive = next;
        if (batch.tint) {
            // Only copy the area sampled by this polygon. Projected
            // extrema are at vertices unless the near plane clips it.
            int left = width, bottom = height, right = 0, top = 0;
            for (auto &vertex : std::span(scene.vertices).subspan(batch.first, batch.count)) {
                auto [px, py, depth] = vertex.position;
                if (depth < near_plane) {
                    left = bottom = 0;
                    right = width;
                    top = height;
                    break;
                }
                int sx = int(std::clamp(px / depth * 0.5f + 0.5f, 0.f, 1.f) * width);
                int sy = int(std::clamp(py / depth * 0.5f + 0.5f, 0.f, 1.f) * height);
                left = std::min(left, std::max(0, sx - 1));
                bottom = std::min(bottom, std::max(0, sy - 1));
                right = std::max(right, std::min(width, sx + 2));
                top = std::max(top, std::min(height, sy + 2));
            }
            glActiveTexture(GL_TEXTURE4);
            glCopyTexSubImage2D(GL_TEXTURE_2D, 0, left, bottom, left, bottom, right - left,
                                top - bottom);
        }
        first.push_back(batch.first);
        counts.push_back(batch.count);
    }
    flush();
    if (auto error = glGetError())
        throw std::runtime_error("OpenGL error " + std::to_string(error));
}
} // namespace fd
