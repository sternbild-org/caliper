// Vulkan images, buffers and timeline events that another interface on the same
// GPU shares, such as the device adapter of a tensor. The code knows no OS, and
// platform/vulkan_handle.h owns the handle that crosses between the interfaces.
//
// Each object keeps its device. The caller keeps each object until the last use
// on both sides ends. A failed call returns nothing and gives the reason in `error`.
// All calls run on the thread that owns the device queue.
#pragma once

#include "compute/gfx/platform/vulkan_handle.h"
#include "compute/gfx/vulkan_device.h"

#include <cstdint>
#include <memory>
#include <string>

namespace caliper_gfx {

// A counter that both sides signal and wait for. Its values only rise.
struct VulkanEvent {
    explicit VulkanEvent(std::shared_ptr<VulkanDevice> owner) : device(std::move(owner)) {}
    VulkanEvent(const VulkanEvent&) = delete;
    ~VulkanEvent();

    bool reached(uint64_t value) const;
    // Blocks the calling thread. False reports a device error, and no wait can follow it.
    bool wait(uint64_t value) const;
    SharedHandle share(std::string* error) const { return export_event(*device, semaphore, error); }

    std::shared_ptr<VulkanDevice> device;
    VkSemaphore semaphore = VK_NULL_HANDLE;
};

// Device memory of one side as a buffer of the other side.
struct VulkanSharedBuffer {
    explicit VulkanSharedBuffer(std::shared_ptr<VulkanDevice> owner) : device(std::move(owner)) {}
    VulkanSharedBuffer(const VulkanSharedBuffer&) = delete;
    ~VulkanSharedBuffer();

    SharedHandle share(std::string* error) const { return export_memory(*device, memory, error); }

    std::shared_ptr<VulkanDevice> device;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize allocated = 0;  // bytes of the memory object, which an importer must name
};

// An RGBA8 image with one level in memory of its own. It stays in the layout
// GENERAL for its life, because the other side knows no Vulkan layouts.
struct VulkanSharedImage {
    explicit VulkanSharedImage(std::shared_ptr<VulkanDevice> owner) : device(std::move(owner)) {}
    VulkanSharedImage(const VulkanSharedImage&) = delete;
    ~VulkanSharedImage();

    SharedHandle share(std::string* error) const { return export_memory(*device, memory, error); }

    std::shared_ptr<VulkanDevice> device;
    VkExtent2D extent{};
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize allocated = 0;
    VkCommandPool commands = VK_NULL_HANDLE;  // of the change to GENERAL
    VkFence changed = VK_NULL_HANDLE;         // signaled at the end of this change

    // The event alone is no proof for Vulkan, because the other side can raise it too.
    bool ready() const;
};

// What a shader samples. An image that serves one texture after another gets a new view for each,
// thus a descriptor of an older texture never names the next one.
struct VulkanSharedView {
    explicit VulkanSharedView(std::shared_ptr<VulkanSharedImage> of) : image(std::move(of)) {}
    VulkanSharedView(const VulkanSharedView&) = delete;
    ~VulkanSharedView();

    std::shared_ptr<VulkanSharedImage> image;
    VkImageView view = VK_NULL_HANDLE;
};

// True when the device can export memory and timeline events by handle.
bool shares_with_devices(const VulkanDevice& device);

std::shared_ptr<VulkanEvent> make_shared_event(std::shared_ptr<VulkanDevice> device, std::string* error);
std::shared_ptr<VulkanSharedBuffer> make_shared_buffer(std::shared_ptr<VulkanDevice> device, VkDeviceSize bytes,
                                                       std::string* error);
// The GPU signals `value` of `ready` when the image has its layout, after the value
// before it. The first writer waits for that value, and the calling thread waits for nothing.
std::shared_ptr<VulkanSharedImage> make_shared_image(std::shared_ptr<VulkanDevice> device, VkExtent2D extent,
                                                     const VulkanEvent& ready, uint64_t value, std::string* error);
std::shared_ptr<VulkanSharedView> make_shared_view(std::shared_ptr<VulkanSharedImage> image, std::string* error);
// A storage buffer over an allocation that the other side exported.
std::shared_ptr<VulkanSharedBuffer> import_shared_buffer(std::shared_ptr<VulkanDevice> device, void* handle,
                                                         VkDeviceSize bytes, std::string* error);

}  // namespace caliper_gfx
