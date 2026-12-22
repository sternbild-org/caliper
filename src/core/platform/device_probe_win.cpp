#include "core/platform/device_probe.h"
#include "protocol/base/cuda_driver.h"
namespace caliper_host {
DeviceInfo detect_device() {
    DeviceInfo info{};   // CPU defaults
    const cudadrv::Api* cu = cudadrv::api();
    if (!cu) return info;

    int count = 0;
    if (cu->cuDeviceGetCount(&count) != cudadrv::CUDA_SUCCESS || count <= 0)
        return info;

    char name[256] = {};
    if (cu->cuDeviceGetName(name, sizeof(name), 0) != cudadrv::CUDA_SUCCESS)
        return info;

    info.kind = CALIPER_DEV_CUDA;
    info.index = 0;
    info.name = name;
    size_t total = 0;
    if (cu->cuDeviceTotalMem(&total, 0) == cudadrv::CUDA_SUCCESS)
        info.free_memory_hint = (uint64_t)total;   // total as the hint; free
                                                   // needs a context (skip)
    return info;
}
}  // namespace caliper_host
