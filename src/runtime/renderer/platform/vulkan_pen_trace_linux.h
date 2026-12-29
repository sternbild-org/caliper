// The frame thread reserves a copy for one submission and collects it after
// its fence. The writer owns only host bytes and drains them at shutdown.
// A failed write leaves the numbered file absent or incomplete.
#pragma once

#include "runtime/renderer/linux_vulkan_targets.h"
#include "runtime/renderer/platform/vulkan_frame_readback_linux.h"

#include <array>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

namespace caliper_host::linux_vk {

class VulkanPenTrace {
public:
    struct Request {
        uint64_t frame = 0;
        std::string path;
    };

    VulkanPenTrace();
    ~VulkanPenTrace();
    const VulkanFrameReadback* prepare(Request request, uint64_t serial, caliper_gfx::VulkanDevice& device,
                                       const Targets& targets, const VulkanFrameReadback* window);
    void complete(uint64_t serial);
    void close();

private:
    struct Image {
        Request request;
        VkFormat format{};
        VkExtent2D size{};
        std::vector<uint8_t> pixels;
    };
    struct Slot {
        VulkanFrameReadback storage;
        const VulkanFrameReadback* source = nullptr;
        uint64_t serial = 0;
        Image image;
    };
    std::array<Slot, kMaxFramesInFlight> slots_;
    std::mutex mutex_;
    std::condition_variable ready_;
    std::queue<Image> writes_;
    bool closing_ = false;
    std::thread writer_;

    void write_images();
};

}  // namespace caliper_host::linux_vk
