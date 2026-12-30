// The Linux renderer attaches a Vulkan window or canvas and coordinates its frames.
// The renderer thread borrows the window and ImGui context until shutdown.
// The live viewer borrows the window's CUDA context and Vulkan queue.
// Attachment failures set start_error(). The frame and texture owners
// manage GPU resources within the lifetime of the display.
#pragma once

#include "compute/gfx/vulkan_graphics.h"
#include "runtime/renderer/host_renderer.h"
#include "runtime/renderer/vulkan_slot.h"

#include <functional>
#include <memory>
#include <string>

namespace caliper_host {

// An image of the caller that takes one canvas frame. Its framebuffer is for canvas_pass().
struct CanvasTarget {
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkExtent2D extent{};
    std::function<void(VkCommandBuffer)> finish;  // records what follows the pass, such as a barrier
};

class LinuxVulkanRenderer : public HostRenderer, public caliper_gfx::VulkanTextureSink {
public:
    std::shared_ptr<caliper_live::SlotSource> slot_source() override;
    virtual VulkanSlotRenderer* slots(std::string& error) = 0;
    // The device and queue of this renderer, or null before start. The
    // instrument host process imports and draws its slot images on it.
    virtual std::shared_ptr<caliper_gfx::VulkanDevice> device() const = 0;
    // The pass of each canvas frame: one cleared RGBA8 image that ends as a color attachment.
    virtual VkRenderPass canvas_pass() const = 0;
    // As canvas_render(), but into the image of the caller and with no copy to the host. It
    // returns after the GPU drew the frame. False reports in `error` why the renderer stopped.
    virtual bool canvas_render_to(const CanvasTarget& target, std::string& error) = 0;
};

}  // namespace caliper_host
