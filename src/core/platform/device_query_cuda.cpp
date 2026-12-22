#include "core/platform/device_query.h"
#include "core/platform/device_probe.h"
// The default device is stable for the lifetime of the host.
namespace caliper_host {
const DeviceInfo& device_info() {
    static const DeviceInfo info = detect_device();
    return info;
}

}  // namespace caliper_host
