// The large fixtures have procedural inputs. Generate the resource bytes of
// the original match tests instead of a separate large data file per case.
#pragma once

#include "support/gfx/picture_compare.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace picture_test {

struct Random {
    std::uint32_t state;
    float next() {
        state = state * 1664525u + 1013904223u;
        return float(state >> 8) / float(1u << 24) * 2.0f - 1.0f;
    }
};

// test_points_match.mm, Cloud and point_rows. The first 256 points
// occupy the foreground and the other points form the slab behind it.
inline Bytes cloud(std::uint32_t count) {
    Random random{12345};
    Bytes data(std::size_t(count) * 32);
    for (std::uint32_t i = 0; i < count; ++i) {
        const float x = random.next(), y = random.next(), z = random.next();
        const float point[] = {x, y, i < 256 ? 0.2f + 0.5f * z : -0.75f + 0.25f * z, 1.0f,
                               float((i * 37) % 256) / 255.0f};
        auto* row = data.data() + std::size_t(i) * 32;
        std::memcpy(row, point, sizeof point);
        std::memcpy(row + sizeof point, &i, sizeof i);
    }
    return data;
}

// test_path_match.mm, knot. The extra row makes path@1 keep every
// second vertex. Each retained vertex keeps its original row number.
inline Bytes knot(bool sampled) {
    constexpr std::uint32_t capacity = 1048576;
    const auto rows = capacity + std::uint32_t(sampled);
    Random random{sampled ? 7u : 6u};
    Bytes data;
    for (std::uint32_t i = 0; i < rows; ++i) {
        float x = 0.002f * random.next();
        const float noise_y = random.next(), noise_z = random.next();
        if (sampled && i % 2) continue;
        const float t = 5.5f * float(i) / float(rows - 1);
        x += 0.8f * std::sin(2.0f * t) + 0.2f * std::cos(5.0f * t);
        // The original three-column knot rounds the trigonometric term
        // first. Keep that order when the compiler specializes the stride.
        const float y = std::fma(0.002f, noise_y, 0.8f * std::cos(3.0f * t));
        const float z = std::fma(0.002f, noise_z, 0.6f * std::sin(5.0f * t + 0.3f));
        const float vertex[] = {x, y, z, float(i)};
        const auto offset = data.size();
        data.resize(offset + sizeof vertex + sizeof i);
        std::memcpy(data.data() + offset, vertex, sizeof vertex);
        std::memcpy(data.data() + offset + sizeof vertex, &i, sizeof i);
    }
    return data;
}

// test_surface_match.mm, terrain and cells_of. This case fills the
// surface entity with 512 by 512 cells. Heights also supply the colors.
inline Bytes terrain() {
    constexpr int side = 512;
    std::vector<float> heights;
    for (int r = 0; r < side; ++r) {
        for (int c = 0; c < side; ++c) {
            const double u = double(r) / (side - 1), v = double(c) / (side - 1);
            const double bump = 0.45 * std::exp(-((u - 0.55) * (u - 0.55) + (v - 0.4) * (v - 0.4)) / 0.03);
            heights.push_back(float(0.35 * std::sin(6.0 * u) * std::cos(4.5 * v) + 0.25 * u + bump));
        }
    }
    const auto range = std::minmax_element(heights.begin(), heights.end());
    const double lo = *range.first, hi = *range.second;
    struct Cell {
        float x, y, height, value;
        int32_t row, column, step, columns;
    };
    Bytes data(heights.size() * sizeof(Cell));
    for (int i = 0; i < side * side; ++i) {
        // The original grid avoids samples on a colormap level boundary.
        float h = heights[i];
        const double level = (double(h) - lo) / (hi - lo) * 255.0 + 0.5;
        const double frac = level - std::floor(level);
        if (level > 0.5 && level < 255.5 && (frac < 1e-3 || frac > 1.0 - 1e-3))
            h = float(double(h) + 2e-3 / 255.0 * (hi - lo));
        const int r = i / side, c = i % side;
        const Cell cell{float(r), float(c), h, h, r, c, -1, side};
        std::memcpy(data.data() + i * sizeof(Cell), &cell, sizeof cell);
    }
    return data;
}

// The capacity cases put large primitives at both ends of each array.
// Keep the order and the packed resources of the three match fixtures.
inline Bytes arrows(std::uint32_t count) {
    struct Arrow {
        float x, y, z, value, dx, dy, dz;
        std::uint32_t index;
    };
    Random random{9};
    Bytes data(count * sizeof(Arrow));
    for (std::uint32_t i = 0; i < count; ++i) {
        const float value = float((i * 37) % 256) / 255.0f;
        Arrow a{random.next(), random.next(), -0.5f + 0.3f * random.next(), value,
                0.03f * random.next(), 0.03f * random.next(), 0, i};
        if (i == 0 || i == count - 1)
            a = {-0.6f, i == 0 ? 0.6f : -0.6f, 0.9f, value, 1.2f, 0, 0, i};
        std::memcpy(data.data() + i * sizeof a, &a, sizeof a);
    }
    return data;
}

// color_vertices and color_boxes use the same opaque sequence.
inline std::uint32_t color(std::uint32_t i) {
    return (i * 53 + 40) % 256 | ((i * 97 + 90) % 256) << 8 | ((i * 31 + 200) % 256) << 16 | 0xff000000u;
}

// box_class and mesh_value both read element i of the color tensor.
inline float channel(std::uint32_t i) {
    return float((color(i / 4) >> (8 * (i % 4))) & 255u) / 255.0f;
}

inline Bytes boxes(std::uint32_t count) {
    struct Box {
        float center[4], half[4], rotation[4];
        std::uint32_t rgba, class_color, index, label;
    };
    Bytes data(count * sizeof(Box));
    for (std::uint32_t i = 0; i < count; ++i) {
        const bool front = i == 0 || i == count - 1;
        const float x = front ? (i == 0 ? -0.5f : 0.5f) : float(i % 64) / 32 - 1;
        const float y = front ? 0 : float(i / 64 % 64) / 32 - 1;
        const float z = front ? 1.3f : float(i / 4096 % 32) / 16 - 1;
        const float h = front ? 0.2f : 0.006f;
        const auto palette = channel(i) == 1.0f ? 0xff0e7fffu : 0xffb4771fu;
        const Box box{{x, y, z, 3}, {h, h, h, 0}, {0, 0, 0, 1}, color(i), palette, i, 0xffffffffu};
        std::memcpy(data.data() + i * sizeof box, &box, sizeof box);
    }
    return data;
}

// test_mesh_match.mm pads a 313 by 313 grid with upright normals and
// copies of its first face. The two front faces use the last five vertices.
inline constexpr std::uint32_t kGrid = 313;
inline constexpr std::uint32_t kVertices = 98304;

inline Bytes vertices() {
    struct Vertex {
        float x, y, z, value, nx, ny, nz;
        std::uint32_t rgba;
    };
    Bytes data(kVertices * sizeof(Vertex));
    for (std::uint32_t i = 0; i < kVertices; ++i) {
        Vertex v{0, 0, 0, channel(i), 0, 0, 1, color(i)};
        if (i < kGrid * kGrid) {
            v.x = -1.0f + 2.0f * float(i % kGrid) / (kGrid - 1);
            v.y = -1.0f + 2.0f * float(i / kGrid) / (kGrid - 1);
            const float sx = std::sin(2 * v.x), cy = std::cos(2 * v.y);
            // The zero base height in grid() also fixes the sign of zero.
            v.z = 0.0f + 0.3f * sx * cy;
            const float dx = 0.6f * std::cos(2 * v.x) * cy;
            const float dy = -0.6f * sx * std::sin(2 * v.y);
            const float length = std::sqrt(dx * dx + dy * dy + 1.0f);
            v.nx = -dx / length;
            v.ny = -dy / length;
            v.nz = 1.0f / length;
        }
        if (i == 0 || i >= kVertices - 5) {
            constexpr float corners[][2] = {{-0.9f, -0.9f}, {0.9f, 0.1f}, {0.1f, 0.9f},
                                             {-0.1f, -0.9f}, {-0.9f, -0.1f}, {0.9f, 0.9f}};
            const auto& p = corners[i == 0 ? 0 : i - (kVertices - 6)];
            v.x = p[0];
            v.y = p[1];
            v.z = 0.9f;
        }
        std::memcpy(data.data() + i * sizeof v, &v, sizeof v);
    }
    return data;
}

inline Bytes attributes() {
    Bytes data(kVertices * 12);  // Index followed by two zero UV coordinates.
    for (std::uint32_t i = 0; i < kVertices; ++i) std::memcpy(data.data() + i * 12, &i, sizeof i);
    return data;
}

inline Bytes faces(std::uint32_t count) {
    std::vector<std::uint32_t> indices;
    for (std::uint32_t j = 0; j + 1 < kGrid; ++j) {
        for (std::uint32_t i = 0; i + 1 < kGrid; ++i) {
            const auto a = j * kGrid + i, c = a + kGrid;
            indices.insert(indices.end(), {a, a + 1, c + 1, a, c + 1, c});
        }
    }
    indices[1] = kVertices - 3;
    indices[2] = kVertices - 2;
    while (indices.size() + 3 < count) indices.insert(indices.end(), {0, 1, kGrid + 1});
    indices.insert(indices.end(), {kVertices - 1, kVertices - 4, kVertices - 5});
    Bytes data(indices.size() * sizeof(std::uint32_t));
    std::memcpy(data.data(), indices.data(), data.size());
    return data;
}

}  // namespace picture_test
