#pragma once
// The pixels that the fixture shows in each frame, for the fixture and for the test that reads them.
#include <cstdint>
#include <vector>

namespace device_tensor {

// The left half of the view is a device tensor, and the right half is an imported allocation.
constexpr int kHalf = 64, kHeight = 48;

// The RGBA8 pixels of one half in the frame `frame`, which counts from 1. The alpha is full.
inline std::vector<uint32_t> pixels(int half, int frame) {
    std::vector<uint32_t> out(size_t(kHalf) * kHeight);
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kHalf; ++x)
            out[size_t(y) * kHalf + x] = 0xff000000u | uint32_t(x * 4) | uint32_t(y * 5) << 8 |
                                         uint32_t(half * 128 + frame * 16) << 16;
    return out;
}

}  // namespace device_tensor
