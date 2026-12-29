// The device service reports the CPU unless it finds exactly one kind of accelerator.
#pragma once
#include <caliper/services/device_v1.h>
#include <cstdint>
#include <string>

namespace caliper_host {

struct DeviceInfo {
    CaliperDeviceKind kind = CALIPER_DEV_CPU;
    int32_t index = 0;
    std::string name = "CPU";
    uint64_t free_memory_hint = 0;   // bytes; 0 = unknown
};

// The service caches the sole available accelerator or the host for the process lifetime.
const DeviceInfo& device_info();

} // namespace caliper_host
