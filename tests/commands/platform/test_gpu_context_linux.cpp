// GPU diagnostics must distinguish a refused context from a missing device.
#include "support/platform/gpu_context.h"

#include <doctest/doctest.h>

TEST_CASE("a refused GPU context reports host memory and the compute processes") {
    using caliper_test::gpu_context_details;
    CHECK(gpu_context_details("Vulkan found no physical device.").empty());
    for (const char* reason : {"cuDevicePrimaryCtxRetain: CUDA_ERROR_OUT_OF_MEMORY",
                               "Vulkan could not create the matched compute device. (VkResult -3)"}) {
        CAPTURE(reason);
        const auto details = gpu_context_details(reason);
        CHECK(details.find("MemAvailable:") != std::string::npos);
        CHECK(details.find("MemFree:") != std::string::npos);
        CHECK(details.find("Cached:") != std::string::npos);
        CHECK(details.find("nvidia-smi") != std::string::npos);
    }
}
