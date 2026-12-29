// The queue owner keeps one timestamp pair per command buffer in flight.
// Read the pair after its fence signals and before the next reset.
#pragma once

#include "compute/gfx/vulkan_device.h"

#include <chrono>
#include <cstdint>
#include <limits>

namespace caliper_gfx {

class VulkanTimestamps {
public:
    VulkanTimestamps() = default;
    VulkanTimestamps(const VulkanTimestamps&) = delete;
    VulkanTimestamps& operator=(const VulkanTimestamps&) = delete;

    ~VulkanTimestamps() {
        if (pool_) device_->vk.vkDestroyQueryPool(device_->device, pool_, nullptr);
    }

    VkResult begin(const VulkanDevice& d, VkCommandBuffer command, uint32_t valid_bits) {
        if (!valid_bits) return VK_SUCCESS;
        if (!pool_) {
            VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            info.queryType = VK_QUERY_TYPE_TIMESTAMP;
            info.queryCount = 2;  // Start and end of this submission.
            VkQueryPool pool;
            const auto result = d.vk.vkCreateQueryPool(d.device, &info, nullptr, &pool);
            if (result != VK_SUCCESS) return result;
            device_ = &d;
            pool_ = pool;
            // Vulkan specifies the valid low bits per queue family. The counter can wrap.
            mask_ = UINT64_MAX >> (std::numeric_limits<uint64_t>::digits - valid_bits);
        }
        d.vk.vkCmdResetQueryPool(command, pool_, 0, 2);
        d.vk.vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, pool_, 0);
        return VK_SUCCESS;
    }

    void end(VkCommandBuffer command) const {
        if (pool_) device_->vk.vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool_, 1);
    }

    VkResult read(double& ms) const {
        ms = kGpuMsNone;
        if (!pool_) return VK_SUCCESS;
        const auto& d = *device_;
        uint64_t ticks[2]{};
        const auto result = d.vk.vkGetQueryPoolResults(d.device, pool_, 0, 2, sizeof(ticks), ticks,
                                                       sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
        if (result == VK_SUCCESS) {
            const auto elapsed = (ticks[1] - ticks[0]) & mask_;
            const std::chrono::duration<double, std::nano> ns(double(elapsed) * d.properties.limits.timestampPeriod);
            ms = std::chrono::duration<double, std::milli>(ns).count();
        }
        return result;
    }

private:
    const VulkanDevice* device_ = nullptr;
    VkQueryPool pool_ = VK_NULL_HANDLE;
    uint64_t mask_ = 0;
};

}  // namespace caliper_gfx
