// Transfer a window or canvas frame to the caller's pixel storage.
#include "runtime/renderer/platform/vulkan_frame_readback_linux.h"

#include <cstring>
#include <utility>

namespace caliper_host::linux_vk {

bool VulkanFrameReadback::prepare(caliper_gfx::VulkanDevice& device, VkExtent2D extent, std::string& error) {
    const VkDeviceSize needed = VkDeviceSize(extent.width) * extent.height * 4;
    if (bytes_.size < needed) {
        caliper_gfx::VulkanBuffer next;
        if (!device.allocate(next, needed, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &error)) return false;
        bytes_ = std::move(next);
    }
    size_ = extent;
    return true;
}

void VulkanFrameReadback::record_copy(const VolkDeviceTable& vk, VkCommandBuffer cmd, VkImage image,
                                      VkImageLayout layout, const VkBufferImageCopy& region) const {
    vk.vkCmdCopyImageToBuffer(cmd, image, layout, bytes_.buffer, 1, &region);
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                            0, 1, &host, 0, nullptr, 0, nullptr);
}

void VulkanFrameReadback::copy_window(VkFormat format, std::vector<uint8_t>* rgba, int* w, int* h) const {
    *w = int(size_.width);
    *h = int(size_.height);
    const auto* src = static_cast<const uint8_t*>(bytes_.mapped);
    const bool bgra = format == VK_FORMAT_B8G8R8A8_UNORM;
    rgba->resize(size_t(*w) * *h * 4);
    for (size_t i = 0; i < rgba->size(); i += 4) {
        (*rgba)[i] = src[i + (bgra ? 2 : 0)];
        (*rgba)[i + 1] = src[i + 1];
        (*rgba)[i + 2] = src[i + (bgra ? 0 : 2)];
        (*rgba)[i + 3] = 255;
    }
}

bool VulkanFrameReadback::copy_canvas(uint8_t* dst, int stride) const {
    const int row = int(size_.width) * 4;
    if (stride < row) return false;
    const auto* src = static_cast<const uint8_t*>(bytes_.mapped);
    for (size_t y = 0; y < size_.height; ++y)
        std::memcpy(dst + y * stride, src + y * row, row);
    return true;
}

}  // namespace caliper_host::linux_vk
