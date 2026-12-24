// Isolated Win32 implementation for NT handle ownership and Vulkan Win32 helpers.
// Includes <windows.h> with WIN32_LEAN_AND_MEAN + NOMINMAX before <volk.h> so
// _WINDOWS_ is defined and volk.h skips its Win32 type shims cleanly.
#include <windows.h>
#include <volk.h>
#include "compute/gfx/platform/vulkan_win32.h"

namespace caliper_gfx {

void close_win32_handle(void* handle) noexcept {
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE) return;
    CloseHandle(static_cast<HANDLE>(handle));
}

Win32Handle duplicate_win32_handle(void* source_handle, std::string* error) {
    if (source_handle == nullptr || source_handle == INVALID_HANDLE_VALUE) {
        if (error) *error = "Cannot duplicate a null or invalid Win32 handle.";
        return {};
    }
    HANDLE dup = nullptr;
    const BOOL ok = DuplicateHandle(GetCurrentProcess(), static_cast<HANDLE>(source_handle),
                                    GetCurrentProcess(), &dup, 0, FALSE, DUPLICATE_SAME_ACCESS);
    if (!ok) {
        const DWORD last_error = GetLastError();
        if (dup != nullptr && dup != INVALID_HANDLE_VALUE) {
            CloseHandle(dup);
        }
        if (error) {
            *error = "DuplicateHandle failed with Win32 error " +
                     std::to_string(static_cast<unsigned long>(last_error)) + ".";
        }
        return {};
    }
    if (dup == nullptr || dup == INVALID_HANDLE_VALUE) {
        if (error) {
            *error = "DuplicateHandle returned a null or invalid Win32 handle.";
        }
        return {};
    }
    return Win32Handle(dup);
}

void* current_module_handle() noexcept {
    return static_cast<void*>(GetModuleHandleW(nullptr));
}

bool process_handle_count(uint32_t* out_count) noexcept {
    if (!out_count) return false;
    DWORD count = 0;
    if (!GetProcessHandleCount(GetCurrentProcess(), &count)) return false;
    *out_count = static_cast<uint32_t>(count);
    return true;
}

Win32Handle export_memory_win32_handle(const VolkDeviceTable& vk, VkDevice device,
                                       VkDeviceMemory memory,
                                       VkExternalMemoryHandleTypeFlagBits handle_type,
                                       std::string* error) {
    if (!vk.vkGetMemoryWin32HandleKHR) {
        if (error) *error = "vkGetMemoryWin32HandleKHR is unavailable on this Vulkan device.";
        return {};
    }
    VkMemoryGetWin32HandleInfoKHR info{VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR};
    info.memory = memory;
    info.handleType = handle_type;
    HANDLE handle = nullptr;
    const VkResult r = vk.vkGetMemoryWin32HandleKHR(device, &info, &handle);
    if (r != VK_SUCCESS) {
        if (error) {
            *error = "vkGetMemoryWin32HandleKHR failed with VkResult " + std::to_string(r) + ".";
        }
        return {};
    }
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE) {
        if (error) {
            *error = "vkGetMemoryWin32HandleKHR returned a null or invalid Win32 handle.";
        }
        return {};
    }
    return Win32Handle(handle);
}

Win32Handle export_semaphore_win32_handle(const VolkDeviceTable& vk, VkDevice device,
                                          VkSemaphore semaphore,
                                          VkExternalSemaphoreHandleTypeFlagBits handle_type,
                                          std::string* error) {
    if (!vk.vkGetSemaphoreWin32HandleKHR) {
        if (error) *error = "vkGetSemaphoreWin32HandleKHR is unavailable on this Vulkan device.";
        return {};
    }
    VkSemaphoreGetWin32HandleInfoKHR info{VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR};
    info.semaphore = semaphore;
    info.handleType = handle_type;
    HANDLE handle = nullptr;
    const VkResult r = vk.vkGetSemaphoreWin32HandleKHR(device, &info, &handle);
    if (r != VK_SUCCESS) {
        if (error) {
            *error = "vkGetSemaphoreWin32HandleKHR failed with VkResult " + std::to_string(r) + ".";
        }
        return {};
    }
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE) {
        if (error) {
            *error = "vkGetSemaphoreWin32HandleKHR returned a null or invalid Win32 handle.";
        }
        return {};
    }
    return Win32Handle(handle);
}

bool create_win32_surface(VkInstance instance, void* hwnd, VkSurfaceKHR* out_surface,
                          std::string* error) {
    if (out_surface) *out_surface = VK_NULL_HANDLE;
    if (instance == VK_NULL_HANDLE || hwnd == nullptr || out_surface == nullptr) {
        if (error) *error = "Invalid arguments to create_win32_surface.";
        return false;
    }
    if (!vkGetInstanceProcAddr) {
        if (error) *error = "vkGetInstanceProcAddr is unavailable.";
        return false;
    }
    auto create_fn = reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(
        vkGetInstanceProcAddr(instance, "vkCreateWin32SurfaceKHR"));
    if (!create_fn) {
        if (error) *error = "vkCreateWin32SurfaceKHR is unavailable on this Vulkan instance.";
        return false;
    }
    VkWin32SurfaceCreateInfoKHR sci{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    sci.hinstance = GetModuleHandleW(nullptr);
    sci.hwnd = static_cast<HWND>(hwnd);
    const VkResult r = create_fn(instance, &sci, nullptr, out_surface);
    if (r != VK_SUCCESS) {
        if (error) {
            *error = "vkCreateWin32SurfaceKHR failed with VkResult " + std::to_string(r) + ".";
        }
        return false;
    }
    return true;
}

bool physical_device_win32_presentation_support(VkInstance instance,
                                                VkPhysicalDevice physical,
                                                uint32_t queue_family_index) noexcept {
    if (instance == VK_NULL_HANDLE || physical == VK_NULL_HANDLE || !vkGetInstanceProcAddr) {
        return false;
    }
    auto support_fn = reinterpret_cast<PFN_vkGetPhysicalDeviceWin32PresentationSupportKHR>(
        vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceWin32PresentationSupportKHR"));
    if (!support_fn) return false;
    return support_fn(physical, queue_family_index) == VK_TRUE;
}

}  // namespace caliper_gfx
