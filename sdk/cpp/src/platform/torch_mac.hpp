#pragma once
#include <torch/mps.h>

namespace caliper::detail {
inline bool install_stream_stage(TensorView&, const torch::Tensor&, DType) { return false; }
inline std::function<void()> program_sync() {
    // Submit outstanding MPS work before the producer reads its buffers.
    return [] {
        if (torch::mps::is_available()) torch::mps::commit();
    };
}
}
