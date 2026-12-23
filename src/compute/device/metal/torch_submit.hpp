#pragma once

#include <torch/mps.h>

namespace caliper::detail {

// Submit outstanding framework writes before the producer reads their
// buffers. A full device wait would stall the caller on unrelated work.
inline void submit_torch_writes() {
    if (torch::mps::is_available()) torch::mps::commit();
}

}  // namespace caliper::detail
