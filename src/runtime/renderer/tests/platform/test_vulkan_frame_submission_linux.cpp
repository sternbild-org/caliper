// A submission without a copy leaves the previous readback intact.
#include "runtime/renderer/platform/vulkan_frame_submission_linux.h"

#include "compute/gfx/vulkan_device.h"
#include "runtime/renderer/platform/vulkan_frame_readback_linux.h"

#include <doctest/doctest.h>

using caliper_host::linux_vk::VulkanFrameReadback;
using caliper_host::linux_vk::VulkanFrameSubmission;

TEST_CASE("only a Vulkan frame with a copy stamps the readback") {
    caliper_gfx::VulkanDevice device;
    VulkanFrameSubmission frames(device, nullptr, VK_NULL_HANDLE);
    VulkanFrameReadback readback;
    frames.record_submission(true, readback);
    CHECK(readback.serial() == 1);
    frames.record_submission(false, readback);
    CHECK(readback.serial() == 1);
    frames.record_submission(true, readback);
    CHECK(readback.serial() == 3);
}
