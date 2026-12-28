// A renderer must import the entire span, including gaps between rows.
#include "runtime/renderer/tensor_extent.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <limits>

TEST_CASE("A tensor import ends after the last addressed element") {
    CaliperTensor t{};
    t.dtype = CALIPER_DT_F32;
    t.ndim = 2;
    t.shape[0] = 2;
    t.shape[1] = 3;
    t.strides[0] = 5;
    t.strides[1] = 1;

    CHECK(caliper_host::tensor_extent_bytes(t) == 8 * sizeof(float));
    t.strides[0] = 0;
    CHECK(caliper_host::tensor_extent_bytes(t) == 3 * sizeof(float));
    t.strides[0] = -1;
    CHECK(caliper_host::tensor_extent_bytes(t) == 0);
    t.strides[0] = std::numeric_limits<int64_t>::max();
    CHECK(caliper_host::tensor_extent_bytes(t) == 0);
}
