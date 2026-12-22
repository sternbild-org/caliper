// Private Vulkan allocation owner for scoped framework memory pools.
#pragma once

#include "compute/gfx/vulkan_device.h"
#include "compute/device/storage.h"

#include <cstdint>
#include <memory>
#include <string>

namespace caliper_producer_linux {

class VulkanPoolSegment final : public caliper::device::PoolSegment {
public:
    static std::shared_ptr<VulkanPoolSegment> create(std::shared_ptr<caliper_gfx::VulkanDevice> device,
                                                  caliper::device::Storage& storage, uint64_t bytes, std::string* error) noexcept;
    ~VulkanPoolSegment() override;
    caliper::device::ExternalMemory external() const override;
    VulkanPoolSegment(const VulkanPoolSegment&) = delete;
    VulkanPoolSegment& operator=(const VulkanPoolSegment&) = delete;

    uint64_t address() const noexcept;
    uint64_t size() const noexcept;
    VkBuffer buffer() const noexcept;
    VkDevice device() const noexcept;

    // Calls use the creating thread and exclude device writes through release().
    // The caller drains device before acquire() and confirms Vulkan completion before release().
    // A failed handoff stops this segment. Its device address must stay unused until teardown.
    bool acquire(std::string* error) noexcept override;
    bool release(std::string* error) noexcept override;

private:
    struct Impl;
    explicit VulkanPoolSegment(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

}  // namespace caliper_producer_linux
