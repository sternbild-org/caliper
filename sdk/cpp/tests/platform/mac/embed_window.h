// The hidden AppKit view and the shared Metal buffer for the window case.
#pragma once

#include "test_hidden_window_mac.h"
#include "test_metal_buf.h"

#include <caliper/embed.hpp>
#include <doctest/doctest.h>

namespace embed_test {

using HiddenWindow = caliper_test::HiddenWindowMac;

inline bool device_available() { return caliper_test::metal_available(); }

inline caliper::TensorView window_tensor(const std::vector<uint8_t>& bytes, size_t offset, int height, int width) {
    auto buffer = caliper_test::make_metal_buffer(bytes.data(), bytes.size());
    REQUIRE(buffer.mtl_buffer != nullptr);
    return caliper::TensorView::from_metal(buffer.mtl_buffer, offset, caliper::DType::F32, {height, width}, {},
                                           buffer.owner);
}

}  // namespace embed_test
