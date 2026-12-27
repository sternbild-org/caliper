// The shared part of the pixel-exact tests of the path from a tensor to a texture: the CPU tensor
// of each backend, whose data the caller owns, and the Dock case. The cases of a backend are in
// platform/gfx_tensor_bridge_mac.cpp (Metal) and platform/gfx_tensor_bridge_linux_win.cpp (Vulkan).
// check_dock() of the test platform reports a missing device or an inapplicable case as a skip.
#include "support/gfx/backend.h"
#include <doctest/doctest.h>

CaliperTensor caliper_test::f32_2d(const float* values, int64_t height, int64_t width) {
    CaliperTensor t{};
    t.struct_size = sizeof(t);
    t.data = const_cast<float*>(values);
    t.dtype = CALIPER_DT_F32;
    t.ndim = 2;
    t.shape[0] = height;
    t.shape[1] = width;
    t.strides[0] = width;
    t.strides[1] = 1;
    t.device = CALIPER_DEV_CPU;
    return t;
}

// ---------------------------------------------------------------------------
// The suite's hidden windows give the test process no Dock icon or menu bar: on
// macOS they are windows of the null platform of GLFW, which starts no AppKit
// application (elsewhere there is nothing to show).
// ---------------------------------------------------------------------------
TEST_CASE("gfx: the test process has no Dock icon or menu bar") {
    caliper_test::check_dock();
}
