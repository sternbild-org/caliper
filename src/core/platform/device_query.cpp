// Report the sole available accelerator for device.v1. C++ serializes the
// initial probe. Without an accelerator the service describes the host.
#include "core/platform/device_query.h"
#include "compute/device/device_adapter.h"

namespace caliper_host {

const DeviceInfo& device_info() {
    static const auto info = [] {
        DeviceInfo result{};
        bool found = false;
        for (const auto& row : caliper::device::device_kinds) {
            if (row.kind == CALIPER_DEV_CPU) continue;
            auto* adapter = caliper::device::find(row.kind);
            if (!adapter) continue;
            auto devices = adapter->probe();
            if (devices.empty()) continue;
            const auto& d = devices.front();
            if (found) return DeviceInfo{};  // device.v1 has no kind selector
            found = true;
            result = DeviceInfo{row.kind, d.index, d.name, d.free_bytes_hint};
        }
        return result;
    }();
    return info;
}

}  // namespace caliper_host
