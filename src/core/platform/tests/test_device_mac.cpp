#include "../../../../tests/support/gpu_skip.h"
#include "core/platform/device_query.h"
#include "compute/device/cuda/cuda_driver.h"
using namespace caliper_host;

TEST_CASE("device: default device type and capacity match this machine" * doctest::test_suite("gpu")) {
    if (caliper_test::force_no_gpu()) CALIPER_SKIP_NO_GPU("no device");
    const DeviceInfo& a = device_info();
    // This repo's suite runs on Apple Silicon (environment-dependent by
    // design — the host's job is to detect THIS machine).
    if (a.kind == CALIPER_DEV_CPU) CALIPER_SKIP_NO_GPU("no Metal device");
    CHECK(a.kind == CALIPER_DEV_METAL);
    CHECK_FALSE(a.name.empty());
    CHECK(a.free_memory_hint > 0);
}
