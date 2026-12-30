// The renderer thread keeps sampled images until the client and the last draw release them.
// The caller owns the display, ImGui context and frame serials. Setup and draw
// failures throw. A refused texture or allocation returns zero or false.
#pragma once

#include "compute/gfx/vulkan_graphics.h"
#include "runtime/renderer/vulkan_slot.h"
#include "runtime/renderer/vulkan_tensors.h"

#include <caliper/tensor.h>

#include <imgui.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace caliper_host::linux_vk {

class Display;

class VulkanUiTextures {
public:
    struct Sample {
        VkImageView view;
        VkImageLayout layout;
        // The client and this sample share the image until both finish with it.
        std::shared_ptr<void> owner;
        uint64_t last_use = 0;

        void used(uint64_t serial) { last_use = serial; }
        bool unused(uint64_t completed) const;
    };

    void attach(Display* owner, ImGuiContext* current);
    void init(caliper_gfx::VulkanTextureSink& sink);
    void shutdown(bool backend);
    const std::shared_ptr<caliper_gfx::Backend>& backend() const { return graphics; }
    VulkanSlotRenderer* slot_renderer(std::string& error);

    // A cached view in a different layout refuses the sample with ID zero.
    std::optional<uint64_t> cached_id(VkImageView view, VkImageLayout layout) const;
    uint64_t add(VkImageView view, VkImageLayout layout, std::shared_ptr<void>&& image);
    void release(uint64_t descriptor);
    void collect(uint64_t completed);
    void draw(ImDrawData* data, VkCommandBuffer cmd, uint64_t serial);

    uint64_t tex_create_rgba8(int w, int h);
    uint64_t tex_imtexture_id(uint64_t tex) const;
    bool tex_upload_rgba8(uint64_t tex, const void* data, int w, int h);
    void retire_texture(uint64_t tex);
    bool paired() const { return tensors != nullptr; }
    CaliperDeviceKind device() const { return tensors->device(); }
    const char* last_path() const { return tensors->last_path(); }
    bool tex_update_from_device(uint64_t tex, const CaliperTensor& tensor, const uint32_t* lut, float vmin,
                                float vmax);
    bool alloc_device_shared(uint64_t tex, uint64_t bytes, void** out);
    uint64_t import_allocation(void* handle, uint64_t bytes);
    void release_allocation(uint64_t id);
    bool tex_update_from_imported(uint64_t tex, uint64_t allocation, uint64_t offset, const CaliperTensor& tensor,
                                  int32_t colormap, float vmin, float vmax);
    void wait_last_update();
    std::vector<std::pair<VkSemaphore, uint64_t>> take_waits();
    VkSemaphore frames() const { return tensors->frames(); }
    std::vector<uint8_t> debug_readback_rgba8(uint64_t id, int w, int h);

private:
    using Samples = std::unordered_map<uint64_t, Sample>;

    Samples::iterator remove(Samples::iterator sample);
    static void forget(ImTextureData* tex);
    void serve(ImTextureData* tex);
    const VulkanTexture* tensor_target(uint64_t tex) const;

    // The owner of a shared font atlas is one of this thread's renderers.
    static thread_local std::unordered_map<ImGuiContext*, VulkanUiTextures*> of_context;
    // The attachment lends both objects until shutdown.
    Display* display = nullptr;
    ImGuiContext* context = nullptr;
    // The window renderer retains the backend until the blueprint page drops its handles.
    std::shared_ptr<caliper_gfx::Backend> graphics;
    std::unique_ptr<VulkanTensors> tensors;  // null: tensors copy through host memory
    std::unique_ptr<VulkanSlotRenderer> slots;
    std::unordered_map<VkImageView, uint64_t> descriptors;
    Samples samples;
    std::unordered_map<uint64_t, VulkanTexture> textures;
};

}  // namespace caliper_host::linux_vk
