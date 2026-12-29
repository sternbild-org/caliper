#include "producer_input.h"
#include "support/gfx/picture_buffer.h"

#include <doctest/doctest.h>

namespace caliper_test {

bool producer_device_available() { return picture_test::available(); }

caliper::TensorView producer_input(const void* data, size_t bytes, caliper::DType dtype, std::vector<int64_t> shape) {
    auto buffer = picture_test::buffer(data, bytes, 0);
    REQUIRE(buffer.data != nullptr);
    // CUDA identifies the first byte by address. A native buffer handle belongs to Metal.
    caliper::TensorView view;
    view.data = buffer.data;
    view.device = caliper::Device::cuda();
    view.dtype = dtype;
    view.shape = std::move(shape);
    view.owner = std::move(buffer.owner);
    return view;
}

}  // namespace caliper_test
