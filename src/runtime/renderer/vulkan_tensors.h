// Instrument textures that take their values from a tensor on the device, with
// no copy through host memory. There are two directions:
//
// - A device kernel reads the tensor and writes an image that Vulkan shares.
// - A Vulkan program reads an allocation that the instrument shares and writes
//   the texture of the graphics layer.
//
// Each texture has one event that both sides raise. A frame waits on the GPU
// for the last write of each image that it draws, and a kernel waits on its
// stream for the last frame that drew its image. No update waits on the host.
// A second image lets a kernel write while a frame still reads the first.
//
// All calls run on the thread of the renderer. A refused update leaves the
// texture as it was, and the reason goes to stderr once.
#pragma once

#include "compute/device/interop.h"
#include "compute/gfx/vulkan_graphics.h"
#include "compute/gfx/vulkan_share.h"

#include <caliper/tensor.h>

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace caliper_host {

struct VulkanTexture {
    int width, height;
    caliper_gfx::Texture handle;
    uint64_t id;  // what the instruments draw, for the life of the texture
};

class VulkanTensors {
public:
    // Null, with the reason, when no device adapter matches this GPU or one side cannot
    // share images and events. `graphics` and `sink` outlive the result.
    static std::unique_ptr<VulkanTensors> create(std::shared_ptr<caliper_gfx::VulkanDevice> device,
                                                 caliper_gfx::Backend& graphics,
                                                 caliper_gfx::VulkanTextureSink& sink, std::string& reason);
    // The queue is idle. The destructor waits for the kernels that still write an image.
    ~VulkanTensors();

    CaliperDeviceKind device() const { return pair_->kind(); }

    bool update(const VulkanTexture& target, const CaliperTensor& tensor, const uint32_t* lut, float vmin, float vmax);
    // Device memory for the values of `target`, or null.
    void* allocate(const VulkanTexture& target, uint64_t bytes);

    uint64_t import_allocation(void* handle, uint64_t bytes);  // 0 on failure
    void release_allocation(uint64_t id);
    bool update_from(const VulkanTexture& target, uint64_t allocation, uint64_t offset, const CaliperTensor& tensor,
                     int32_t colormap, float vmin, float vmax);

    // A host upload wrote the texture of the graphics layer, thus frames draw that one again.
    void show_layer(const VulkanTexture& target);
    // The objects go when both sides finished their last use.
    void retire(const VulkanTexture& target);

    const char* last_path() const { return last_path_; }
    void wait_last_update();
    // The pixels of the image that `id` names, a texture or one descriptor that a frame drew.
    // Empty when no kernel wrote that image.
    std::vector<uint8_t> read(uint64_t id);

    // Frame `frame` draws `id`. Returns the descriptor of the newest image.
    uint64_t draw(uint64_t id, uint64_t frame);
    // The events that the next frame waits for. The frame then signals its number on frames().
    std::vector<std::pair<VkSemaphore, uint64_t>> take_waits();
    VkSemaphore frames() const { return frames_->semaphore; }
    // Frees the retired textures. CUDA waits here for the queued work of each stream of the
    // context, and a second thread would not help, because its launches wait too.
    void collect(uint64_t completed);

private:
    struct Image {
        std::shared_ptr<caliper_gfx::VulkanSharedImage> shared;
        std::shared_ptr<caliper::device::SharedImage> writer;
        uint64_t descriptor = 0;
        uint64_t frame = 0;  // the last frame that drew it since its last write
    };
    struct State {
        VulkanTexture target;
        std::shared_ptr<caliper_gfx::VulkanEvent> event;
        std::shared_ptr<caliper::device::SharedEvent> producer;
        uint64_t value = 0;  // the last value that a side raises
        Image images[2];
        int front = -1;      // -1: the layer's texture
        std::shared_ptr<caliper_gfx::VulkanSharedBuffer> buffer;
        std::shared_ptr<caliper::device::SharedBuffer> memory;
        uint64_t frame = 0;
        caliper_gfx::Serial serial = 0;
    };
    struct Program {
        caliper_gfx::Program program;
        caliper_gfx::Pipeline pipeline;
        caliper_gfx::BindGroup colors;  // of the colormap only
        const uint16_t* workgroup = nullptr;
    };
    struct Allocation {
        caliper_gfx::Buffer buffer;
        uint64_t bytes;
    };

    VulkanTensors(std::shared_ptr<caliper_gfx::VulkanDevice> device, caliper_gfx::Backend& graphics,
                  caliper_gfx::VulkanTextureSink& sink)
        : device_(std::move(device)), graphics_(graphics), sink_(sink) {}

    bool refuse(const std::string& reason);
    State* state(const VulkanTexture& target);
    bool prepare(State& s, Image& image);
    Program* program(bool colormap);
    void show(State& s, int front);

    std::shared_ptr<caliper_gfx::VulkanDevice> device_;
    caliper_gfx::Backend& graphics_;
    caliper_gfx::VulkanTextureSink& sink_;
    std::unique_ptr<caliper::device::Interop> pair_;
    std::shared_ptr<caliper_gfx::VulkanEvent> frames_;
    std::shared_ptr<caliper::device::SharedEvent> device_frames_;
    std::unordered_map<uint64_t, std::unique_ptr<State>> states_;  // by the layer's texture
    std::unordered_map<uint64_t, State*> drawn_;                   // by each descriptor of a texture
    std::vector<std::unique_ptr<State>> retired_;
    std::unordered_map<VkSemaphore, uint64_t> waits_;
    std::unordered_map<uint64_t, Allocation> allocations_;
    uint64_t last_allocation_ = 0;
    Program programs_[2];
    std::shared_ptr<caliper_gfx::VulkanEvent> last_event_;
    uint64_t last_value_ = 0;
    caliper_gfx::Serial last_serial_ = 0;
    const char* last_path_ = "cpu-staged";
    std::unordered_set<std::string> reported_;
};

}  // namespace caliper_host
