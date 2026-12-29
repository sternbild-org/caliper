// Leaves LibTorch tensor views on the synchronous path for host transfers.
// The caller thread stages the tensor.
#pragma once

namespace caliper::detail {
// A host sender stages the tensor on the caller thread.
inline void stage_on_stream(TensorView&, const at::Tensor&, DType) {}
}  // namespace caliper::detail
