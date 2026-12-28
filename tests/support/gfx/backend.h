#pragma once
#include "runtime/tensor_bridge/tensor_bridge.h"
#include "runtime/renderer/host_renderer.h"
#include <functional>
#include <vector>

namespace caliper_test {
// A backend under test: its bridge + renderer + a readback for verification.
struct Backend {
    caliper_host::TensorBridge* bridge = nullptr;
    caliper_host::HostRenderer* renderer = nullptr;
    std::function<std::vector<uint8_t>(CaliperTextureId, int, int)> readback;
};

// Tensor shape and strides use row-major order on every backend.
CaliperTensor f32_2d(const float* values, int64_t height, int64_t width);

Backend vk_backend();
// Starts the renderer of vk_backend() again, thus it holds no object of an earlier case. It drew one
// frame, because the upload of the font atlas waits for the queue.
Backend new_vk_backend();
bool vk_cuda_ready();
bool vulkan_available();
void check_dock();

// Cases of the CUDA paths. `buffer` forces the path below the direct one, where a renderer has one.
void mapped_sizes(bool buffer);
void burst_updates(bool buffer);
void mixed_updates(bool buffer);
void shared_memory(bool buffer);
}
