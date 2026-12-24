#pragma once
#include <stdexcept>
namespace mnist {
inline bool mps_available() { return false; }
inline void sync_mps() {}
inline void require_mps() {
    throw std::runtime_error("--device mps is only available on Apple Silicon macOS");
}
}
