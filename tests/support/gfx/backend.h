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

Backend vk_backend();
bool vk_cuda_ready();
bool vulkan_available();
}
