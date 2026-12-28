// Vulkan Win32 extension helpers.
// This header uses Vulkan core types. Callers can include it before or after <volk.h>.
#pragma once

#include "compute/device/platform/handle_win.h"

#include <vulkan/vulkan_core.h>

#include <cstdint>
#include <string>

struct VolkDeviceTable;

namespace caliper_gfx {

// Exports a Vulkan memory object as an owned Win32 NT handle via vkGetMemoryWin32HandleKHR.
Win32Handle export_memory_win32_handle(const VolkDeviceTable& vk, VkDevice device,
                                       VkDeviceMemory memory,
                                       VkExternalMemoryHandleTypeFlagBits handle_type,
                                       std::string* error = nullptr);

// Exports a Vulkan semaphore as an owned Win32 NT handle via vkGetSemaphoreWin32HandleKHR.
Win32Handle export_semaphore_win32_handle(const VolkDeviceTable& vk, VkDevice device,
                                          VkSemaphore semaphore,
                                          VkExternalSemaphoreHandleTypeFlagBits handle_type,
                                          std::string* error = nullptr);

// Creates a Win32 VkSurfaceKHR for the given HWND using the current module HINSTANCE.
bool create_win32_surface(VkInstance instance, void* hwnd, VkSurfaceKHR* out_surface,
                          std::string* error = nullptr);

// Queries vkGetPhysicalDeviceWin32PresentationSupportKHR for the given queue family.
bool physical_device_win32_presentation_support(VkInstance instance,
                                                VkPhysicalDevice physical,
                                                uint32_t queue_family_index) noexcept;

}  // namespace caliper_gfx
