#pragma once

#include "support/match_reference.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace picture_test {

using Bytes = std::vector<std::uint8_t>;

// Each row names its original PNG. A subset of the suite cannot use the
// sequential file numbers that match_reference::picture assigns at run time.
inline Bytes reference(const std::string& file, int size) {
    const auto path = std::filesystem::path(match_reference::root()) / CALIPER_MATCH_SUITE / file;
    int width = 0, height = 0, channels = 0;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> image(
        stbi_load(path.string().c_str(), &width, &height, &channels, 4), stbi_image_free);
    REQUIRE_MESSAGE(image, path.string());
    REQUIRE(width == size);
    REQUIRE(height == size);
    return {image.get(), image.get() + std::size_t(size) * size * 4};
}

inline int channel_gap(const Bytes& actual, std::size_t i, const Bytes& expected, std::size_t j) {
    int gap = 0;
    for (int c = 0; c < 4; ++c)
        gap = std::max(gap, std::abs(actual[4 * i + c] - expected[4 * j + c]));
    return gap;
}

// As in gfx_scene_view.cpp, compare the same pixel inside one shape. At
// edges the original renderer can round a silhouette to an adjacent pixel.
// tests/support/match_references/README.md identifies the source images.
inline void compare(const std::string& file, int size, const Bytes& pixels,
                    const std::vector<std::uint64_t>& ids, int interior_gap) {
    CAPTURE(file);
    const Bytes expected = reference(file, size);
    REQUIRE(pixels.size() == expected.size());
    REQUIRE(ids.size() == std::size_t(size) * size);
    std::size_t failed = 0;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const auto i = std::size_t(y) * size + x;
            const int gap = channel_gap(pixels, i, expected, i);
            if (gap == 0) continue;
            bool interior = ids[i] != 0;
            int best = gap;
            for (int row = std::max(0, y - 1); row <= std::min(size - 1, y + 1); ++row) {
                for (int col = std::max(0, x - 1); col <= std::min(size - 1, x + 1); ++col) {
                    const auto j = std::size_t(row) * size + col;
                    interior &= ids[j] == ids[i];
                    best = std::min(best, channel_gap(pixels, i, expected, j));
                }
            }
            if (interior ? gap > interior_gap : best > 1) {
                if (failed == 0) MESSAGE("First difference at (", x, ", ", y, "), gap ", gap, ", nearest ", best);
                ++failed;
            }
        }
    }
    CHECK(failed == 0);
}

}  // namespace picture_test
