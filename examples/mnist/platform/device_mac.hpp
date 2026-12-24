#pragma once
#include <torch/torch.h>
namespace mnist {
inline bool mps_available() { return torch::mps::is_available(); }
inline void sync_mps() { torch::mps::synchronize(); }
inline void require_mps() {
    if (!mps_available()) throw std::runtime_error("--device mps requested, but MPS is unavailable");
}
}
