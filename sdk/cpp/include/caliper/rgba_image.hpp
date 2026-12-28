// RgbaImage stores packed RGBA8 pixels for the caller without a renderer.
// The caller owns the image and controls access to its writable fields.
// An invalid size or incomplete buffer makes empty() true and save_png() fail.
#pragma once

#include <caliper/detail/png.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace caliper::embed {

namespace detail {

// Each pixel needs four bytes. The row stride must fit int and the buffer must fit size_t.
inline bool checked_rgba_bytes(int width, int height, size_t* out_bytes, int* out_stride = nullptr) noexcept {
    if (width <= 0 || height <= 0) return false;
    const uint64_t w64 = static_cast<uint64_t>(width);
    const uint64_t h64 = static_cast<uint64_t>(height);
    if (w64 > static_cast<uint64_t>((std::numeric_limits<int>::max)()) / 4ull) return false;
    const uint64_t row64 = w64 * 4ull;
    const uint64_t max_sz = static_cast<uint64_t>((std::numeric_limits<size_t>::max)());
    if (h64 > max_sz / row64) return false;
    *out_bytes = static_cast<size_t>(h64 * row64);
    if (out_stride != nullptr) *out_stride = static_cast<int>(row64);
    return true;
}

}  // namespace detail

struct RgbaImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pixels;

    bool empty() const noexcept {
        size_t need = 0;
        if (!detail::checked_rgba_bytes(width, height, &need)) return true;
        return pixels.size() < need;
    }

    int stride_bytes() const noexcept {
        size_t need = 0;
        int stride = 0;
        return detail::checked_rgba_bytes(width, height, &need, &stride) ? stride : 0;
    }

    size_t pixel_count() const noexcept {
        size_t need = 0;
        return detail::checked_rgba_bytes(width, height, &need) ? (need / 4u) : 0u;
    }

    const uint8_t* data() const noexcept { return pixels.data(); }
    uint8_t* data() noexcept { return pixels.data(); }

    bool save_png(const std::string& path) const {
        if (empty()) return false;
        return write_png(path, pixels.data(), width, height, stride_bytes());
    }
};

}  // namespace caliper::embed
