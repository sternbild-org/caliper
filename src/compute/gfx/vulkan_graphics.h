// Private bridge between the graphics layer and the desktop ImGui context.
// The producer and its Python wheel do not link the desktop backends.
#pragma once

#include "compute/gfx/vulkan_device.h"

namespace caliper_gfx {

class VulkanTextureSink {
public:
    virtual ~VulkanTextureSink() = default;
    // Keep the image and its descriptor until the UI submission retires.
    virtual uint64_t sample(VkImageView view, VkImageLayout layout, std::shared_ptr<void> image) = 0;
    // Frees a descriptor that no frame uses any more, with its hold on the image. 0 names none.
    virtual void release(uint64_t descriptor) = 0;
};

std::unique_ptr<Backend> make_vulkan_graphics(std::shared_ptr<VulkanDevice> device,
                                              VulkanTextureSink& textures, std::string* error);

}  // namespace caliper_gfx
