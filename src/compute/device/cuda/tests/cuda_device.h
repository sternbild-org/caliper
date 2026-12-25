#pragma once
// The first line of each case that runs a kernel. A machine with no visible CUDA device skips the case and says
// why, and with CALIPER_REQUIRE_GPU=1 the case fails.
#include "../../../../../tests/support/gpu_skip.h"

#include "compute/device/device_adapter.h"

#define CALIPER_NEEDS_CUDA_DEVICE()                                                                         \
    do {                                                                                                    \
        const auto* cuda = ::caliper::device::find(CALIPER_DEV_CUDA);                                       \
        if (::caliper_test::force_no_gpu() || !cuda || cuda->probe().empty())                               \
            CALIPER_SKIP_NO_GPU("no CUDA device is visible");                                               \
    } while (0)
