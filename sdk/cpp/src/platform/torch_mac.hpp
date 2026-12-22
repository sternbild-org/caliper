#pragma once
#include <torch/mps.h>

namespace caliper::detail {
inline bool install_stream_stage(TensorView&, const torch::Tensor&, DType) { return false; }
inline void install_program_sync(SessionLease& session) {
    // Submit outstanding MPS work before the producer reads its buffers.
    session.set_pre_program_sync([] {
        if (torch::mps::is_available()) torch::mps::commit();
    });
}
}
