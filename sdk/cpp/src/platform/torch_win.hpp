#pragma once

namespace caliper::detail {
// Windows stages on the caller thread and has no local GPU producer.
inline bool install_stream_stage(TensorView&, const torch::Tensor&, DType) { return false; }
inline void install_program_sync(SessionLease&) {}
}
