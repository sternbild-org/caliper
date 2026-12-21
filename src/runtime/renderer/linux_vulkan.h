// The live viewer borrows the window's CUDA context and Vulkan queue.
#pragma once

#include "compute/gfx/vulkan_graphics.h"
#include "runtime/renderer/vulkan_slot.h"
#include "runtime/renderer/host_renderer.h"

namespace caliper_host {

class LinuxVulkanRenderer : public HostRenderer, public caliper_gfx::VulkanTextureSink {
public:
    std::shared_ptr<caliper_live::SlotSource> make_slot_source(caliper::device::DeviceAdapter& adapter);
    virtual VulkanSlotRenderer* slots(std::string& error) = 0;
    // The device and queue of this renderer, or null before start. The
    // instrument host process imports and draws its slot images on it.
    virtual std::shared_ptr<caliper_gfx::VulkanDevice> device() const = 0;
};

}  // namespace caliper_host
