// File descriptors of Vulkan memory and events. A descriptor travels as the
// pointer value of its number, thus none of them has the number 0.
#include "compute/gfx/platform/vulkan_handle.h"

#include <cstdint>

#include <fcntl.h>
#include <unistd.h>

namespace caliper_gfx {
namespace {

int descriptor(void* handle) { return int(reinterpret_cast<intptr_t>(handle)); }

// A duplicate above the standard streams that no child process inherits.
int duplicate(int fd) { return fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1); }

SharedHandle own(VkResult result, int fd, const char* what, std::string* error) {
    int kept = -1;
    if (result == VK_SUCCESS && fd >= 0) {
        kept = duplicate(fd);
        close(fd);
    }
    if (kept >= 0) return SharedHandle(reinterpret_cast<void*>(intptr_t(kept)));
    if (error) *error = std::string("Vulkan could not export the ") + what + " (VkResult " + std::to_string(result) + ").";
    return {};
}

}  // namespace

const VkExternalMemoryHandleTypeFlagBits kSharedMemory = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
const VkExternalSemaphoreHandleTypeFlagBits kSharedEvent = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;

SharedHandle::~SharedHandle() {
    if (handle_) close(descriptor(handle_));
}

bool shares_handles(const VulkanDevice& device) { return device.external_fd; }

SharedHandle export_memory(const VulkanDevice& device, VkDeviceMemory memory, std::string* error) {
    VkMemoryGetFdInfoKHR info{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR};
    info.memory = memory;
    info.handleType = kSharedMemory;
    int fd = -1;
    return own(device.vk.vkGetMemoryFdKHR(device.device, &info, &fd), fd, "memory", error);
}

SharedHandle export_event(const VulkanDevice& device, VkSemaphore semaphore, std::string* error) {
    VkSemaphoreGetFdInfoKHR info{VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR};
    info.semaphore = semaphore;
    info.handleType = kSharedEvent;
    int fd = -1;
    return own(device.vk.vkGetSemaphoreFdKHR(device.device, &info, &fd), fd, "event", error);
}

VkResult import_memory(const VulkanDevice& device, VkMemoryAllocateInfo request, void* handle, VkDeviceMemory* out) {
    VkImportMemoryFdInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, request.pNext};
    import.handleType = kSharedMemory;
    import.fd = duplicate(descriptor(handle));
    if (import.fd < 0) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    request.pNext = &import;
    const auto result = device.vk.vkAllocateMemory(device.device, &request, nullptr, out);
    if (result != VK_SUCCESS) close(import.fd);  // The driver takes the descriptor of a successful import.
    return result;
}

}  // namespace caliper_gfx
