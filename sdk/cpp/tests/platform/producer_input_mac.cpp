#include "producer_input.h"
#include "test_metal_buf.h"

#include <doctest/doctest.h>

namespace caliper_test {

bool producer_device_available() { return metal_available(); }

caliper::TensorView producer_input(const void* data, size_t bytes, caliper::DType dtype, std::vector<int64_t> shape) {
    auto buffer = make_metal_buffer(data, bytes);
    REQUIRE(buffer.mtl_buffer != nullptr);
    return caliper::TensorView::from_metal(buffer.mtl_buffer, 0, dtype, std::move(shape), {}, buffer.owner);
}

}  // namespace caliper_test
