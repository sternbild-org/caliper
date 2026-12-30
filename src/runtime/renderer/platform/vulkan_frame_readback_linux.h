// Keep the mapped copy of the last frame on the renderer thread.
// The renderer waits for the submission before it reads the pixels.
// If allocation fails, prepare returns false with the device error.
#pragma once

#include "compute/gfx/vulkan_device.h"

#include <cstdint>
#include <string>
#include <vector>

namespace caliper_host::linux_vk {

class VulkanFrameReadback {
public:
    VkBuffer buffer() const { return bytes_.buffer; }
    bool mapped() const { return bytes_.mapped != nullptr; }
    uint64_t serial() const { return serial_; }
    void submitted(uint64_t serial) { serial_ = serial; }
    void invalidate() { serial_ = 0; }
    void discard(uint64_t serial) {
        if (serial_ == serial) invalidate();
    }

    bool prepare(caliper_gfx::VulkanDevice& device, VkExtent2D extent, std::string& error);
    void record_copy(const VolkDeviceTable& vk, VkCommandBuffer cmd, VkImage image,
                     VkImageLayout layout, const VkBufferImageCopy& region) const;
    void copy_window(VkFormat format, std::vector<uint8_t>* rgba, int* w, int* h) const;
    bool copy_canvas(uint8_t* dst, int stride) const;

private:
    caliper_gfx::VulkanBuffer bytes_;
    VkExtent2D size_{};
    uint64_t serial_ = 0;
};

}  // namespace caliper_host::linux_vk
