// The renderer thread submits each Vulkan frame and tracks completion before resource reuse.
// The attachment owns the device and window until the targets go. It releases
// frame resources after the UI backends. Vulkan errors throw. An unavailable
// image defers the draw. Texture and capture requests stay with their owners.
#pragma once

#include "compute/gfx/vulkan_device.h"
#include "runtime/renderer/linux_vulkan.h"
#include "runtime/renderer/linux_vulkan_targets.h"
#include "runtime/renderer/platform/vulkan_frame_readback_linux.h"

#include <array>
#include <cstdint>

namespace caliper_host::linux_vk {

class Display;
class VulkanUiTextures;

class VulkanFrameSubmission {
public:
    VulkanFrameSubmission(caliper_gfx::VulkanDevice& device, GLFWwindow* window, VkSurfaceKHR surface);
    void check_surface() const;
    void init(int w, int h, VulkanFrameReadback& readback);
    void shutdown();

    VkRenderPass pass() const { return targets.pass; }
    VkFormat format() const { return targets.format; }
    VkExtent2D extent() const { return targets.extent; }
    VkExtent2D requested() const { return targets.requested; }
    void request_rebuild() { rebuild = true; }
    void resize_canvas(VkExtent2D size);

    bool acquire(const Display* display, VulkanUiTextures& ui);
    void retire_last();
    bool poll_copy(uint64_t serial);
    void wait_canvas();
    uint64_t completed_serial() const { return completed; }
    void submit(VulkanUiTextures& ui, VulkanFrameReadback& readback, ImDrawData* data, bool copy,
                ImDrawData* page = nullptr, const CanvasTarget* into = nullptr);
    // Only a successful queue submission gives the frame and its copy a serial.
    void record_submission(bool copy, VulkanFrameReadback& readback);
    void present(VulkanFrameReadback& readback);

private:
    struct Frame {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer command = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkSemaphore acquired = VK_NULL_HANDLE;
        uint64_t serial = 0;
    };

    Frame& next();
    bool retire(Frame& frame, bool wait);

    caliper_gfx::VulkanDevice& d;
    Targets targets;
    GLFWwindow* window;
    bool rebuild = false;
    uint32_t image_index = 0;
    std::array<Frame, kMaxFramesInFlight> frames{};
    uint64_t submitted = 0;
    uint64_t completed = 0;
};

}  // namespace caliper_host::linux_vk
