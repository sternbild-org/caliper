// Check which frame a failed presentation can discard without a device.
#include "runtime/renderer/platform/vulkan_frame_readback_linux.h"

#include <doctest/doctest.h>

using caliper_host::linux_vk::VulkanFrameReadback;

TEST_CASE("an out-of-date presentation discards only its own readback") {
    VulkanFrameReadback readback;
    CHECK_FALSE(readback.mapped());
    CHECK(readback.buffer() == VK_NULL_HANDLE);
    CHECK(readback.serial() == 0);
    readback.submitted(1);
    readback.discard(2);
    CHECK(readback.serial() == 1);
    readback.discard(1);
    CHECK(readback.serial() == 0);
    readback.submitted(3);
    readback.invalidate();
    CHECK(readback.serial() == 0);
}
