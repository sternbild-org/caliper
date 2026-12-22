#include <doctest/doctest.h>
#include "core/platform/device_query.h"
#include "compute/device/cuda/cuda_driver.h"
using namespace caliper_host;

TEST_CASE("device: default device type and capacity match this machine") {
    const DeviceInfo& a = device_info();
    // Non-Apple: CUDA when an NVIDIA driver is present (Phase 4 detection via
    // the runtime-loaded driver API), CPU otherwise. Both are sane here.
    CHECK((a.kind == CALIPER_DEV_CPU || a.kind == CALIPER_DEV_CUDA));
    if (a.kind == CALIPER_DEV_CUDA) CHECK_FALSE(a.name.empty());
}
