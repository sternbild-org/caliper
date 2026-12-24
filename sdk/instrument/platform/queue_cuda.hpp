#pragma once
#include <c10/cuda/CUDAStream.h>
namespace caliper::adapters::detail {
inline bool has_producer_stream(const at::Tensor& tensor) { return tensor.is_cuda(); }
inline void* producer_stream(const at::Tensor& tensor) {
    return reinterpret_cast<void*>(at::cuda::getCurrentCUDAStream(tensor.device().index()).stream());
}
inline void mps_synchronize_serialized() { torch::mps::synchronize(); }
}  // namespace caliper::adapters::detail
