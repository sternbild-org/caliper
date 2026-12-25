#include "support/gfx/picture_device.h"
#include "support/match_reference.h"

#include "compute/device/device_adapter.h"
#include "compute/device/storage.h"
#include "compute/gfx/vulkan_graphics.h"
#include "compute/gfx/vulkan_surface.h"
#include "gpu/shaders/generated/programs_vulkan.h"

#include <doctest/doctest.h>

namespace picture_test {
namespace gfx = caliper_gfx;

namespace {
// An offscreen target needs no descriptor for a window.
struct OffscreenSink final : gfx::VulkanTextureSink {
    uint64_t sample(VkImageView, VkImageLayout, std::shared_ptr<void>) override { return 0; }
};
}  // namespace

void with_device(Draw draw) {
    std::string error;
    auto* adapter = caliper::device::find(CALIPER_DEV_CUDA);
    REQUIRE(adapter != nullptr);
    auto storage = adapter->open_storage(0, error);
    REQUIRE_MESSAGE(bool(storage), error);
    gfx::VulkanSurface offscreen;
    auto device = gfx::make_vulkan_device(storage->uuid(), &error, true, &offscreen);
    REQUIRE_MESSAGE(bool(device), error);
    OffscreenSink sink;
    auto backend = gfx::make_vulkan_graphics(device, sink, &error);
    REQUIRE_MESSAGE(bool(backend), error);

    VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    info.pNext = &driver;
    const auto properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
        vkGetInstanceProcAddr(device->instance, "vkGetPhysicalDeviceProperties2"));
    REQUIRE(properties != nullptr);
    properties(device->physical, &info);
    const auto* profile = match_reference::profile(info.properties.deviceName, driver.driverInfo);
    draw(*backend, gfx::shaders::kVulkanPrograms, profile);
    backend.reset();
    device.reset();
    CHECK_MESSAGE(storage->close(&error), error);
}

}  // namespace picture_test
