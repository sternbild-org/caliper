#pragma once
// CUDA streams of a test. A held stream keeps its work until the test opens the gate, thus a call that waits for the
// stream on the CPU never returns.
#include "support/gfx/cuda_tensor.h"

#include <cuda_runtime.h>
#include <doctest/doctest.h>

#include <cstdint>
#include <future>
#include <utility>

namespace caliper_test {

struct Stream {
    cudaStream_t stream = nullptr;
    Stream() { REQUIRE(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) == cudaSuccess); }
    Stream(const Stream&) = delete;
    ~Stream() {
        cudaStreamSynchronize(stream);
        cudaStreamDestroy(stream);
    }
    void copy(cudadrv::CUdeviceptr to, const CudaTensor& from) {
        REQUIRE(cudaMemcpyAsync(reinterpret_cast<void*>(to), from.t.data, from.bytes, cudaMemcpyDeviceToDevice,
                                stream) == cudaSuccess);
    }
};

// Work on this stream starts when the test opens the gate. CUDA runs the host functions of all
// streams in one thread, thus a second held stream also starts behind the first one.
struct HeldStream : Stream {
    std::promise<void> gate;
    std::shared_future<void> opened = gate.get_future().share();
    bool open_ = false;

    HeldStream() {
        REQUIRE(cudaLaunchHostFunc(stream, [](void* p) { static_cast<HeldStream*>(p)->opened.wait(); }, this) ==
                cudaSuccess);
    }
    ~HeldStream() {
        open();
        cudaStreamSynchronize(stream);
    }
    void open() {
        if (!std::exchange(open_, true)) gate.set_value();
    }
    bool held() const { return cudaStreamQuery(stream) == cudaErrorNotReady; }
};

}  // namespace caliper_test
