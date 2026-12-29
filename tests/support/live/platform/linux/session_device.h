// A POSIX live segment exposes host pages. Map them for the CUDA write in the slot test.
#pragma once

#include <caliper/live.h>
#include <caliper/tensor.h>
#include <cuda_runtime_api.h>
#include <doctest/doctest.h>

namespace live_test {

// The view reports the stream adapter that reads the pages.
inline constexpr auto segment_device = CALIPER_DEV_CUDA;

inline bool can_write(const CaliperLiveSegmentInfo&) {
    int count = 0;
    const auto status = cudaGetDeviceCount(&count);
    REQUIRE_MESSAGE((status == cudaSuccess || status == cudaErrorNoDevice), cudaGetErrorString(status));
    return count > 0;
}

inline void fill_slot(const CaliperLiveSegmentInfo& info, size_t offset, size_t length, uint8_t value) {
    REQUIRE(cudaHostRegister(info.host_ptr, info.segment_bytes, cudaHostRegisterMapped) == cudaSuccess);
    struct Mapping {
        void* base;
        ~Mapping() { CHECK(cudaHostUnregister(base) == cudaSuccess); }
    } mapping{info.host_ptr};

    void* address = nullptr;
    REQUIRE(cudaHostGetDevicePointer(&address, info.host_ptr, 0) == cudaSuccess);
    REQUIRE(cudaMemset(static_cast<uint8_t*>(address) + offset, value, length) == cudaSuccess);
    REQUIRE(cudaDeviceSynchronize() == cudaSuccess);
}

}  // namespace live_test
