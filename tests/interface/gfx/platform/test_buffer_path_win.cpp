// The path of the Windows renderer below the direct one: a copy on the device into a shared
// buffer, and one Vulkan pass from there into the texture.
#include "support/gfx/backend.h"
#include "support/gpu_skip.h"

#include <doctest/doctest.h>

TEST_CASE("gfx/Vulkan+CUDA buffer path: device f32+LUT takes the compute path, pixel-exact") {
    if (!caliper_test::vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    caliper_test::mapped_sizes(true);
}

TEST_CASE("gfx/Vulkan+CUDA buffer path: burst updates pipeline in order, final frame pixel-exact") {
    if (!caliper_test::vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    caliper_test::burst_updates(true);
}

TEST_CASE("gfx/Vulkan+CUDA buffer path: direct, buffer and CPU-staged updates mix on one texture") {
    if (!caliper_test::vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    caliper_test::mixed_updates(true);
}

TEST_CASE("gfx/Vulkan+CUDA buffer path: alloc_shared is device-backed and zero-copy, pixel-exact") {
    if (!caliper_test::vk_cuda_ready()) CALIPER_SKIP_NO_GPU("no CUDA interop / not single-GPU");
    caliper_test::shared_memory(true);
}
