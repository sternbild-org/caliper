#include <doctest/doctest.h>

#include "compute/device/cuda/cuda_storage.h"


#include <cstdint>
#include <limits>
#include <string>
#include <utility>

namespace {
using namespace caliper_producer_linux;

TensorView tensor(uint32_t dtype = CALIPER_PRODUCER_F32) {
    TensorView view;
    view.data = 0x20000;
    view.byte_offset = 256;
    view.byte_size = 24;
    view.device_ordinal = 2;
    view.dtype = dtype;
    view.shape = {2, 3};
    view.strides = {3, 1};
    return view;
}
}  // namespace

TEST_CASE("CUDA views give the address and the complete extent of the tensor") {
    ViewRange range;
    std::string error;
    auto view = tensor();
    REQUIRE(validate_cuda_view(view, 2, &range, &error));
    CHECK(range.address == 0x20100);
    CHECK(range.logical_bytes == 24);
    CHECK(range.binding_bytes == 24);
    CHECK(range.elements == 6);

    // A contiguous reshape changes the shape and keeps the same memory.
    view.shape = {3, 2};
    view.strides = {2, 1};
    REQUIRE(validate_cuda_view(view, 2, &range, &error));
    CHECK(range.elements == 6);
    view.strides.clear();
    CHECK(validate_cuda_view(view, 2, &range, &error));
}

TEST_CASE("CUDA views reject transposes even when their square shape stays the same") {
    ViewRange range;
    std::string error;
    auto view = tensor();
    view.shape = {3, 3};
    view.strides = {1, 3};
    view.byte_size = 36;
    CHECK_FALSE(validate_cuda_view(view, 2, &range, &error));
    CHECK(range.logical_bytes == 0);
    view.strides = {3, 1};
    CHECK(validate_cuda_view(view, 2, &range, &error));
    view.shape = {3, 1, 3};
    view.strides = {3, 100, 1};
    CHECK(validate_cuda_view(view, 2, &range, &error));
    view.strides[1] = -1;
    CHECK_FALSE(validate_cuda_view(view, 2, &range, &error));
}

TEST_CASE("CUDA views reject another device, an unknown element type and a wrong size") {
    ViewRange range;
    std::string error;
    auto view = tensor();
    CHECK_FALSE(validate_cuda_view(view, 0, &range, &error));
    view.dtype = 99;
    CHECK_FALSE(validate_cuda_view(view, 2, &range, &error));
    view.dtype = CALIPER_PRODUCER_F32;
    view.byte_size = 23;
    CHECK_FALSE(validate_cuda_view(view, 2, &range, &error));
}

TEST_CASE("CUDA views start at a word and end after a complete word") {
    ViewRange range;
    std::string error;
    auto view = tensor(CALIPER_PRODUCER_U8);
    view.byte_size = 3;
    view.shape = {3};
    view.strides = {1};
    REQUIRE(validate_cuda_view(view, 2, &range, &error));
    CHECK(range.logical_bytes == 3);
    CHECK(range.binding_bytes == 4);
    CHECK(range.elements == 3);
    view.byte_offset = 257;
    CHECK_FALSE(validate_cuda_view(view, 2, &range, &error));
    CHECK(error == "The tensor address is not a multiple of 4 bytes.");
    CHECK(range.binding_bytes == 0);
}

TEST_CASE("CUDA views reject an empty shape and an overflow of the shape or the address") {
    ViewRange range;
    std::string error;
    auto view = tensor();
    view.shape = {std::numeric_limits<int64_t>::max(), 3};
    view.strides.clear();
    CHECK_FALSE(validate_cuda_view(view, 2, &range, &error));
    view = tensor();
    view.shape = {0, 3};
    CHECK_FALSE(validate_cuda_view(view, 2, &range, &error));
    view = tensor();
    view.data = std::numeric_limits<uint64_t>::max() - 15;
    CHECK_FALSE(validate_cuda_view(view, 2, &range, &error));
    view.byte_offset = 0;
    CHECK_FALSE(validate_cuda_view(view, 2, &range, &error));
}
