// The OS handle of Vulkan memory and of Vulkan events, which another interface
// on the same GPU can import. One platform file per OS implements this header.
#pragma once

#include "compute/gfx/vulkan_device.h"

#include <string>
#include <utility>

namespace caliper_gfx {

// Owns one handle of this process and closes it. An importer takes a duplicate,
// thus the owner can go right after the import.
class SharedHandle {
public:
    SharedHandle() = default;
    explicit SharedHandle(void* handle) : handle_(handle) {}
    SharedHandle(SharedHandle&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}
    SharedHandle& operator=(SharedHandle&& other) noexcept {
        std::swap(handle_, other.handle_);
        return *this;
    }
    ~SharedHandle();

    void* get() const { return handle_; }
    explicit operator bool() const { return handle_ != nullptr; }

private:
    void* handle_ = nullptr;
};

// The handle types of this OS, for the capability queries and the export requests.
extern const VkExternalMemoryHandleTypeFlagBits kSharedMemory;
extern const VkExternalSemaphoreHandleTypeFlagBits kSharedEvent;

// True when the device has the extensions that these calls need.
bool shares_handles(const VulkanDevice& device);

SharedHandle export_memory(const VulkanDevice& device, VkDeviceMemory memory, std::string* error);
SharedHandle export_event(const VulkanDevice& device, VkSemaphore semaphore, std::string* error);
// Allocates `request` from the memory of the handle. The caller keeps its handle.
VkResult import_memory(const VulkanDevice& device, VkMemoryAllocateInfo request, void* handle, VkDeviceMemory* out);

}  // namespace caliper_gfx
