// A replay can draw a sampled image after the client drops its reference.
#include "runtime/renderer/platform/vulkan_ui_textures_linux.h"

#include <doctest/doctest.h>

#include <memory>

using caliper_host::linux_vk::VulkanUiTextures;

TEST_CASE("a Vulkan sample waits for the client and the last replay") {
    auto client = std::make_shared<int>();
    VulkanUiTextures::Sample sample{VK_NULL_HANDLE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, client};
    sample.used(1);
    CHECK_FALSE(sample.unused(1));
    sample.used(2);
    client.reset();
    CHECK_FALSE(sample.unused(1));
    CHECK(sample.unused(2));
}
