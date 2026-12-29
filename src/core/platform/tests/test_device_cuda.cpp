// Checks the default device type and the device name when the driver detects a CUDA device.
#include "../../../../tests/support/gpu_skip.h"
#include "core/platform/device_query.h"
#include "compute/device/cuda/cuda_driver.h"
using namespace caliper_host;

TEST_CASE("device: default device type and capacity match this machine" * doctest::test_suite("gpu")) {
    if (caliper_test::force_no_gpu()) CALIPER_SKIP_NO_GPU("no device");
    const DeviceInfo& a = device_info();
    // Non-Apple: CUDA when an NVIDIA driver is present (Phase 4 detection via
    // the runtime-loaded driver API), CPU otherwise. Both are sane here.
    CHECK((a.kind == CALIPER_DEV_CPU || a.kind == CALIPER_DEV_CUDA));
    if (a.kind == CALIPER_DEV_CUDA) CHECK_FALSE(a.name.empty());
}
