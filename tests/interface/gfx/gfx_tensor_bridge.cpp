// Each backend uses the same CPU tensor layout. The caller owns the data.
// The Dock case delegates the device check and skip to the test platform.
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
