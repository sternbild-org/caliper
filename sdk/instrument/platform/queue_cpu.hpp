#pragma once
namespace caliper::adapters::detail {
inline bool has_producer_stream(const at::Tensor&) { return false; }
inline void* producer_stream(const at::Tensor&) { return nullptr; }
inline void mps_synchronize_serialized() { torch::mps::synchronize(); }
}  // namespace caliper::adapters::detail
