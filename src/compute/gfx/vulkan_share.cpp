#include "compute/gfx/vulkan_share.h"

namespace caliper_gfx {
namespace {

constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkImageUsageFlags kImageUsage =
    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
constexpr VkBufferUsageFlags kBufferUsage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
constexpr VkImageSubresourceRange kLevel{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

bool check(VkResult result, const char* what, std::string* error) {
    if (result == VK_SUCCESS) return true;
    if (error) *error = std::string(what) + " (VkResult " + std::to_string(result) + ").";
    return false;
}

bool refuse(const char* why, std::string* error) {
    if (error) *error = why;
    return false;
}

// Another device can load its own functions into the volk globals.
template <class Function> Function instance_function(const VulkanDevice& d, const char* name) {
    return reinterpret_cast<Function>(vkGetInstanceProcAddr(d.instance, name));
}

bool can_share_buffer(const VulkanDevice& d, VkExternalMemoryFeatureFlags needed) {
    const auto query = instance_function<PFN_vkGetPhysicalDeviceExternalBufferProperties>(
        d, "vkGetPhysicalDeviceExternalBufferProperties");
    VkPhysicalDeviceExternalBufferInfo info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO};
    info.usage = kBufferUsage;
    info.handleType = kSharedMemory;
    VkExternalBufferProperties found{VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
    query(d.physical, &info, &found);
    const auto features = found.externalMemoryProperties.externalMemoryFeatures;
    // An importer of a buffer names no dedicated owner.
    return (features & needed) == needed && !(features & VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT);
}

bool can_share_image(const VulkanDevice& d, VkExtent2D extent) {
    const auto query = instance_function<PFN_vkGetPhysicalDeviceImageFormatProperties2>(
        d, "vkGetPhysicalDeviceImageFormatProperties2");
    VkPhysicalDeviceExternalImageFormatInfo external{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
    external.handleType = kSharedMemory;
    VkPhysicalDeviceImageFormatInfo2 info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, &external};
    info.format = kFormat;
    info.type = VK_IMAGE_TYPE_2D;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = kImageUsage;
    VkExternalImageFormatProperties shared{VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
    VkImageFormatProperties2 found{VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, &shared};
    if (query(d.physical, &info, &found) != VK_SUCCESS) return false;
    const auto& most = found.imageFormatProperties.maxExtent;
    return extent.width && extent.height && extent.width <= most.width && extent.height <= most.height &&
           (shared.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT);
}

// Device memory for `needs`, new for an export or from the memory of `handle`.
bool allocate(const VulkanDevice& d, const VkMemoryRequirements& needs, const void* chain, void* handle,
              VkDeviceSize bytes, VkDeviceMemory* out, std::string* error) {
    VkExportMemoryAllocateInfo exported{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, chain};
    exported.handleTypes = kSharedMemory;
    VkMemoryAllocateInfo request{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, handle ? chain : &exported};
    request.allocationSize = bytes;
    request.memoryTypeIndex = d.memory_type(needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (request.memoryTypeIndex == VK_MAX_MEMORY_TYPES)
        return refuse("No device-local memory fits the shared resource.", error);
    return check(handle ? import_memory(d, request, handle, out)
                        : d.vk.vkAllocateMemory(d.device, &request, nullptr, out),
                 handle ? "Vulkan could not import the device allocation" : "Vulkan could not allocate shared memory",
                 error);
}

std::shared_ptr<VulkanSharedBuffer> shared_buffer(std::shared_ptr<VulkanDevice> device, void* handle,
                                                  VkDeviceSize bytes, std::string* error) {
    const auto& d = *device;
    if (!shares_with_devices(d) || !can_share_buffer(d, handle ? VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT
                                                              : VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT)) {
        refuse("This Vulkan device cannot share a buffer.", error);
        return {};
    }
    auto out = std::make_shared<VulkanSharedBuffer>(std::move(device));
    VkExternalMemoryBufferCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
    external.handleTypes = kSharedMemory;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &external};
    info.size = bytes;
    info.usage = kBufferUsage;
    if (!check(d.vk.vkCreateBuffer(d.device, &info, nullptr, &out->buffer), "Vulkan could not create the shared buffer",
               error)) return {};
    VkMemoryRequirements needs{};
    d.vk.vkGetBufferMemoryRequirements(d.device, out->buffer, &needs);
    if (handle && needs.size > bytes) {
        refuse("The device allocation is smaller than its Vulkan buffer.", error);
        return {};
    }
    out->allocated = handle ? bytes : needs.size;
    if (!allocate(d, needs, nullptr, handle, out->allocated, &out->memory, error) ||
        !check(d.vk.vkBindBufferMemory(d.device, out->buffer, out->memory, 0), "Vulkan could not bind the shared buffer",
               error)) return {};
    return out;
}

// Puts the new image into the layout GENERAL and signals the event behind it.
bool prepare(const VulkanDevice& d, VulkanSharedImage& image, const VulkanEvent& ready, uint64_t value,
             std::string* error) {
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool.queueFamilyIndex = d.family;
    VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocation.commandBufferCount = 1;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VkCommandBuffer command = VK_NULL_HANDLE;
    const VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (!check(d.vk.vkCreateCommandPool(d.device, &pool, nullptr, &image.commands), "vkCreateCommandPool", error) ||
        !check(d.vk.vkCreateFence(d.device, &fence, nullptr, &image.changed), "vkCreateFence", error)) return false;
    allocation.commandPool = image.commands;
    if (!check(d.vk.vkAllocateCommandBuffers(d.device, &allocation, &command), "vkAllocateCommandBuffers", error) ||
        !check(d.vk.vkBeginCommandBuffer(command, &begin), "vkBeginCommandBuffer", error)) return false;
    VkImageMemoryBarrier change{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    change.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    change.srcQueueFamilyIndex = change.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    change.image = image.image;
    change.subresourceRange = kLevel;
    // The barrier starts behind the wait, and the signal covers all stages behind the barrier.
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    d.vk.vkCmdPipelineBarrier(command, stage, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0,
                              0, nullptr, 0, nullptr, 1, &change);
    if (!check(d.vk.vkEndCommandBuffer(command), "vkEndCommandBuffer", error)) return false;
    // The other side can still owe the value before this one, and a counter only rises.
    const uint64_t previous = value - 1;
    VkTimelineSemaphoreSubmitInfo values{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    values.waitSemaphoreValueCount = values.signalSemaphoreValueCount = 1;
    values.pWaitSemaphoreValues = &previous;
    values.pSignalSemaphoreValues = &value;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO, &values};
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &ready.semaphore;
    submit.pWaitDstStageMask = &stage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &ready.semaphore;
    return check(d.vk.vkQueueSubmit(d.queue, 1, &submit, image.changed), "vkQueueSubmit", error);
}

}  // namespace

VulkanEvent::~VulkanEvent() {
    if (semaphore) device->vk.vkDestroySemaphore(device->device, semaphore, nullptr);
}

bool VulkanEvent::reached(uint64_t value) const {
    uint64_t now = 0;
    return device->vk.vkGetSemaphoreCounterValueKHR(device->device, semaphore, &now) == VK_SUCCESS && now >= value;
}

bool VulkanEvent::wait(uint64_t value) const {
    VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    info.semaphoreCount = 1;
    info.pSemaphores = &semaphore;
    info.pValues = &value;
    return device->vk.vkWaitSemaphoresKHR(device->device, &info, UINT64_MAX) == VK_SUCCESS;
}

VulkanSharedBuffer::~VulkanSharedBuffer() {
    if (buffer) device->vk.vkDestroyBuffer(device->device, buffer, nullptr);
    if (memory) device->vk.vkFreeMemory(device->device, memory, nullptr);
}

VulkanSharedImage::~VulkanSharedImage() {
    const auto& d = *device;
    if (commands) d.vk.vkDestroyCommandPool(d.device, commands, nullptr);
    if (changed) d.vk.vkDestroyFence(d.device, changed, nullptr);
    if (image) d.vk.vkDestroyImage(d.device, image, nullptr);
    if (memory) d.vk.vkFreeMemory(d.device, memory, nullptr);
}

bool VulkanSharedImage::ready() const {
    return device->vk.vkGetFenceStatus(device->device, changed) == VK_SUCCESS;
}

VulkanSharedView::~VulkanSharedView() {
    const auto& d = *image->device;
    if (view) d.vk.vkDestroyImageView(d.device, view, nullptr);
}

bool shares_with_devices(const VulkanDevice& d) { return d.timeline && shares_handles(d); }

std::shared_ptr<VulkanEvent> make_shared_event(std::shared_ptr<VulkanDevice> device, std::string* error) {
    const auto& d = *device;
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    const auto query = instance_function<PFN_vkGetPhysicalDeviceExternalSemaphoreProperties>(
        d, "vkGetPhysicalDeviceExternalSemaphoreProperties");
    VkPhysicalDeviceExternalSemaphoreInfo wanted{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO, &type};
    wanted.handleType = kSharedEvent;
    VkExternalSemaphoreProperties found{VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
    if (shares_with_devices(d)) query(d.physical, &wanted, &found);
    if (!(found.externalSemaphoreFeatures & VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT)) {
        refuse("This Vulkan device cannot share a timeline event.", error);
        return {};
    }
    auto out = std::make_shared<VulkanEvent>(std::move(device));
    VkExportSemaphoreCreateInfo exported{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO, &type};
    exported.handleTypes = kSharedEvent;
    VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &exported};
    if (!check(d.vk.vkCreateSemaphore(d.device, &info, nullptr, &out->semaphore),
               "Vulkan could not create the shared event", error)) return {};
    return out;
}

std::shared_ptr<VulkanSharedBuffer> make_shared_buffer(std::shared_ptr<VulkanDevice> device, VkDeviceSize bytes,
                                                       std::string* error) {
    return shared_buffer(std::move(device), nullptr, bytes, error);
}

std::shared_ptr<VulkanSharedBuffer> import_shared_buffer(std::shared_ptr<VulkanDevice> device, void* handle,
                                                         VkDeviceSize bytes, std::string* error) {
    if (!handle) {
        refuse("The device allocation has no handle.", error);
        return {};
    }
    return shared_buffer(std::move(device), handle, bytes, error);
}

std::shared_ptr<VulkanSharedImage> make_shared_image(std::shared_ptr<VulkanDevice> device, VkExtent2D extent,
                                                     const VulkanEvent& ready, uint64_t value, std::string* error) {
    const auto& d = *device;
    if (!shares_with_devices(d) || !can_share_image(d, extent)) {
        refuse("This Vulkan device cannot share an image of this size.", error);
        return {};
    }
    auto out = std::make_shared<VulkanSharedImage>(std::move(device));
    out->extent = extent;
    VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    external.handleTypes = kSharedMemory;
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &external};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = kFormat;
    info.extent = {extent.width, extent.height, 1};
    info.mipLevels = info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = kImageUsage;
    if (!check(d.vk.vkCreateImage(d.device, &info, nullptr, &out->image), "Vulkan could not create the shared image",
               error)) return {};
    VkMemoryRequirements needs{};
    d.vk.vkGetImageMemoryRequirements(d.device, out->image, &needs);
    out->allocated = needs.size;
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.image = out->image;
    if (!allocate(d, needs, &dedicated, nullptr, needs.size, &out->memory, error) ||
        !check(d.vk.vkBindImageMemory(d.device, out->image, out->memory, 0), "Vulkan could not bind the shared image",
               error) || !prepare(d, *out, ready, value, error)) return {};
    return out;
}

std::shared_ptr<VulkanSharedView> make_shared_view(std::shared_ptr<VulkanSharedImage> image, std::string* error) {
    const auto& d = *image->device;
    auto out = std::make_shared<VulkanSharedView>(std::move(image));
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = out->image->image;
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    info.format = kFormat;
    info.subresourceRange = kLevel;
    if (!check(d.vk.vkCreateImageView(d.device, &info, nullptr, &out->view), "Vulkan could not view the shared image",
               error)) return {};
    return out;
}

}  // namespace caliper_gfx
