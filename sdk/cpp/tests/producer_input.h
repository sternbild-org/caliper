#pragma once

#include <caliper/caliper.hpp>

namespace caliper_test {

bool producer_device_available();

// The view keeps its allocation alive across publication and rebind.
caliper::TensorView producer_input(const void* data, size_t bytes, caliper::DType dtype, std::vector<int64_t> shape);

}  // namespace caliper_test
