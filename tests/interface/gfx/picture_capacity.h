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

}  // namespace picture_test
