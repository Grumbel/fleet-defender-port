// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "renderer.hpp"
#define GL_GLEXT_PROTOTYPES
#include <GL/glcorearb.h>
#include <algorithm>
#include <stdexcept>

namespace fd {
namespace {
const char *vertex_shader = R"(#version 330 core
layout(location=0) in vec3 position;
layout(location=1) in vec3 attributes;
layout(location=2) in vec3 material;
uniform mat3 basis;
uniform vec2 scale;
out vec3 uvColor;
flat out ivec3 surface;
void main() {
    vec3 p = position * basis;
    float depth = 3.0 - p.z;
    gl_Position = vec4(p.xy * scale, 1.02 * depth - 0.202, depth);
    uvColor = attributes;
    surface = ivec3(material);
}
)";

const char *fragment_shader = R"(#version 330 core
uniform usampler2DArray pages;
uniform sampler2D palettes;
in vec3 uvColor;
flat in ivec3 surface;
out vec4 color;
void main() {
    int index = int(round(uvColor.z));
    if (surface.z != 0) {
        ivec2 uv = ivec2(round(uvColor.xy));
        index = int(texelFetch(pages, ivec3(uv, surface.x), 0).r);
        if (surface.z == 2 && index == 0) discard;
        index = (index + surface.y) & 255;
    }
    color = texelFetch(palettes, ivec2(index, surface.x), 0);
}
)";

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
    static_assert(sizeof(DrawVertex) == 9 * sizeof(float));
    for (unsigned i = 0; i < 3; ++i) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, 3, GL_FLOAT, GL_FALSE, sizeof(DrawVertex),
                              reinterpret_cast<void *>(i * sizeof(Vec3)));
    }

    std::vector<std::uint8_t> indices(65536 * pages.size()), palettes;
    for (unsigned i = 0; i < pages.size(); ++i) {
        auto &page = pages[i];
        if (page.indices.size() > 65536)
            throw std::runtime_error("texture exceeds one 256x256 page");
        std::ranges::copy(page.indices, indices.begin() + 65536 * i);
        palettes.insert(palettes.end(), page.palette.begin(), page.palette.end());
    }
    glGenTextures(2, textures);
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
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, 256, pages.size(), 0, GL_RGB, GL_UNSIGNED_BYTE,
                 palettes.data());
}
Renderer::~Renderer() {
    glDeleteTextures(2, textures);
    glDeleteBuffers(1, &buffer);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
}

void Renderer::draw(const Scene &scene, const View &view, int width, int height) {
    glUseProgram(program);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, textures[0]);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, textures[1]);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glClearColor(0.13f, 0.2f, 0.28f, 1);
    glViewport(0, 0, width, height);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glPolygonMode(GL_FRONT_AND_BACK, view.wireframe ? GL_LINE : GL_FILL);
    auto basis = view.basis();
    glUniformMatrix3fv(glGetUniformLocation(program, "basis"), 1, GL_FALSE, basis[0].data());
    float scale = 3.1f * view.zoom * std::min(width, height);
    glUniform2f(glGetUniformLocation(program, "scale"), scale / width, scale / height);
    glBufferData(GL_ARRAY_BUFFER, sizeof(DrawVertex) * scene.vertices.size(), scene.vertices.data(),
                 GL_STREAM_DRAW);
    for (auto batch : scene.batches) {
        GLenum primitive = batch.count == 1   ? GL_POINTS
                           : batch.count == 2 ? GL_LINES
                                              : GL_TRIANGLE_FAN;
        glDrawArrays(primitive, batch.first, batch.count);
    }
    if (auto error = glGetError())
        throw std::runtime_error("OpenGL error " + std::to_string(error));
}
} // namespace fd
