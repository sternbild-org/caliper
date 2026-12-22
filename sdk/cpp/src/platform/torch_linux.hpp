#pragma once
#include <caliper/detail/torch_cuda.hpp>

namespace caliper::detail {
inline bool install_stream_stage(TensorView& view, const torch::Tensor& tensor, DType dtype) {
    // The slot writer must detect stream capture before it submits work.
    if constexpr (!CaptureCheck<c10::Stream>::available) return false;
    view.to_cpu = torch_stage(tensor, dtype);
    return true;
}
inline std::function<void()> program_sync() { return {}; }
}
