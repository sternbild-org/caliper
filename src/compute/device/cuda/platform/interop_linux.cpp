// Linux shares memory through the Vulkan allocation pool. It has no
// native image handle to pair with the CUDA driver.
#include "compute/device/device_adapter.h"

namespace caliper::device {
std::unique_ptr<Interop> pair_device(const uint8_t*) { return {}; }
}  // namespace caliper::device
