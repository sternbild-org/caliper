// A refused canvas must leave the renderer unattached and report the latest reason.
#include "runtime/renderer/linux_vulkan.h"

#include "runtime/renderer/host_renderer.h"

#include <doctest/doctest.h>

using caliper_host::HostRenderer;
using caliper_host::LinuxVulkanRenderer;

TEST_CASE("a Linux canvas refusal replaces the start error without a device") {
    auto renderer = caliper_host::make_vulkan_renderer();
    auto* vulkan = dynamic_cast<LinuxVulkanRenderer*>(renderer.get());
    REQUIRE(vulkan);
    CHECK_FALSE(vulkan->canvas_init(nullptr, HostRenderer::CANVAS_WINDOW, 1, 1));
    CHECK(vulkan->start_error() == "Linux supports only offscreen canvas attachment.");
    CHECK_FALSE(vulkan->canvas_init(nullptr, HostRenderer::CANVAS_OFFSCREEN, 0, 1));
    CHECK(vulkan->start_error() == "The canvas size is not positive.");
    CHECK_FALSE(vulkan->device());
    CHECK(vulkan->canvas_pass() == VK_NULL_HANDLE);
}
