#include "core/platform/device_probe.h"
#include "protocol/base/cuda_driver.h"
namespace caliper_host {
DeviceInfo detect_device() {
    DeviceInfo info{};   // CPU defaults
    const auto& probe = cudadrv::default_device_probe();
    if (!probe.found) return info;

    info.kind = CALIPER_DEV_CUDA;
    info.index = 0;
    info.name = probe.name[0] ? probe.name : "CUDA";
    info.free_memory_hint = probe.total_bytes;
    return info;
}
}  // namespace caliper_host
