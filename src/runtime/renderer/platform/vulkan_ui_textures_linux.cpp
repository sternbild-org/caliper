// A replay can extend the life of a sample without a second lookup of its descriptor.
#include "runtime/renderer/platform/vulkan_ui_textures_linux.h"

#include "compute/gfx/vulkan_backend.h"
#include "runtime/loading/load_ui_textures.h"
#include "runtime/renderer/linux_vulkan_targets.h"
#include "runtime/renderer/platform/vulkan_display_binding_linux.h"
#include "runtime/ui/frame_textures.h"

#include <backends/imgui_impl_vulkan.h>
#include <imgui_internal.h>

#include <cstdio>
#include <stdexcept>
#include <utility>

namespace caliper_host::linux_vk {
namespace gpu = caliper_gfx;

thread_local std::unordered_map<ImGuiContext*, VulkanUiTextures*> VulkanUiTextures::of_context;

bool VulkanUiTextures::Sample::unused(uint64_t completed) const {
    return last_use <= completed && owner.use_count() == 1;
}

void VulkanUiTextures::attach(Display* owner, ImGuiContext* current) {
    display = owner;
    context = current;
    of_context.emplace(context, this);
}

void VulkanUiTextures::init(gpu::VulkanTextureSink& sink) {
    std::string error;
    graphics = gpu::make_vulkan_graphics(display->device(), sink, &error);
    if (!graphics) throw std::runtime_error(error);
    std::string reason;
    tensors = VulkanTensors::create(display->device(), *graphics, sink, reason);
    if (!tensors) std::fprintf(stderr, "[vulkan] Tensors copy through host memory. %s\n", reason.c_str());
}

void VulkanUiTextures::shutdown(bool backend) {
    of_context.erase(context);
    if (backend) {
        caliper_ui::list_owned_textures();   // the list of the last frame can name freed atlas pages
        for (auto* tex : ImGui::GetPlatformIO().Textures)
            if (samples.count(tex->TexID)) forget(tex);
    }
    for (auto& entry : samples)
        ImGui_ImplVulkan_RemoveTexture(reinterpret_cast<VkDescriptorSet>(entry.first));
    samples.clear();
    slots.reset();
    tensors.reset();
    for (auto& entry : textures) graphics->release(entry.second.handle);
    graphics.reset();
}

VulkanSlotRenderer* VulkanUiTextures::slot_renderer(std::string& error) {
    if (!slots)
        slots = VulkanSlotRenderer::create(display->device(), display->context(), error);
    return slots.get();
}

std::optional<uint64_t> VulkanUiTextures::cached_id(VkImageView view, VkImageLayout layout) const {
    const auto found = descriptors.find(view);
    if (found != descriptors.end()) {
        const auto& cached = samples.at(found->second);
        return cached.layout == layout ? found->second : 0;
    }
    return std::nullopt;
}

uint64_t VulkanUiTextures::add(VkImageView view, VkImageLayout layout, std::shared_ptr<void>&& image) {
    const auto set = ImGui_ImplVulkan_AddTexture(view, layout);
    if (!set) return 0;
    const auto id = reinterpret_cast<uint64_t>(set);
    samples.emplace(id, Sample{view, layout, std::move(image)});
    descriptors.emplace(view, id);
    return id;
}

void VulkanUiTextures::release(uint64_t descriptor) {
    const auto found = samples.find(descriptor);
    if (found == samples.end()) return;
    Context current(context);
    remove(found);
}

void VulkanUiTextures::collect(uint64_t completed) {
    graphics->poll();
    if (gpu::vulkan_device_lost(*graphics)) check(VK_ERROR_DEVICE_LOST, "Vulkan graphics");
    if (tensors) tensors->frames_ended(completed);
    // A scene or held replay may keep an ID long after its first sample.
    // Keep one owner here until both the client and the final UI read end.
    for (auto it = samples.begin(); it != samples.end();) {
        const auto& sample = it->second;
        if (sample.unused(completed)) it = remove(it);
        else ++it;
    }
}

void VulkanUiTextures::draw(ImDrawData* data, VkCommandBuffer cmd, uint64_t serial) {
    Dispatch dispatch(display);
    // The atlas can grow while a shared canvas draws. Allocate and
    // update those pages in the owner's pool, which outlives the canvas.
    // The owner does not record that a canvas drew its page. A canvas
    // frame ends on the GPU before canvas_render() returns, thus the
    // owner never releases a page that such a frame still reads.
    auto* atlas = ImGui::GetIO().Fonts;
    if (atlas->OwnerContext && atlas->OwnerContext != context) {
        const auto owner = of_context.find(atlas->OwnerContext);
        if (owner == of_context.end())
            throw std::runtime_error("The owner of the shared font atlas has no renderer.");
        update_textures(atlas->TexList, [&](ImTextureData* tex) { owner->second->serve(tex); });
    }
    if (data->Textures) update_textures(*data->Textures, [this](ImTextureData* tex) { serve(tex); });
    if (tensors)
        for (auto* list : data->CmdLists)
            for (auto& command : list->CmdBuffer)
                if (!command.UserCallback && !command.TexRef._TexData)
                    command.TexRef._TexID = tensors->draw(command.TexRef._TexID, serial);
    auto* textures = std::exchange(data->Textures, nullptr);  // serve() did each request of this draw
    ImGui_ImplVulkan_RenderDrawData(data, cmd);
    data->Textures = textures;
    // A replay can use the raw ID without another call to sample().
    for (const auto* list : data->CmdLists)
        for (const auto& command : list->CmdBuffer) {
            if (command.UserCallback) continue;
            auto it = samples.find(command.TexRef.GetTexID());
            if (it != samples.end()) it->second.used(serial);
        }
}

uint64_t VulkanUiTextures::tex_create_rgba8(int w, int h) {
    auto& g = *graphics;
    const auto texture = g.create_texture({uint32_t(w), uint32_t(h), gpu::Format::RGBA8Unorm,
        gpu::kSampled | gpu::kStorageTex | gpu::kCopyDstTex | gpu::kCopySrcTex, "caliper.texture"});
    if (!texture) return 0;
    // The graphics backend clears an unwritten kCopyDstTex on first sample.
    const uint64_t id = g.imgui_texture_id(texture);
    if (!id) {
        g.release(texture);
        return 0;
    }
    textures.emplace(texture.id, VulkanTexture{w, h, texture, id});
    return texture.id;
}

uint64_t VulkanUiTextures::tex_imtexture_id(uint64_t tex) const {
    const auto it = textures.find(tex);
    return it == textures.end() ? 0 : it->second.id;
}

bool VulkanUiTextures::tex_upload_rgba8(uint64_t tex, const void* data, int w, int h) {
    const auto it = textures.find(tex);
    if (it == textures.end()) return false;
    const auto& t = it->second;
    // The gfx write hook records a refused upload on the image. Check
    // that the backend can sample this write before reporting success.
    if (w != t.width || h != t.height || !graphics->write_texture(t.handle, data, uint32_t(w) * 4) ||
        graphics->imgui_texture_id(t.handle) != t.id) return false;
    if (tensors) tensors->show_layer(t);
    return true;
}

void VulkanUiTextures::retire_texture(uint64_t tex) {
    const auto it = textures.find(tex);
    if (it == textures.end()) return;
    if (tensors) tensors->retire(it->second);
    graphics->release(it->second.handle);
    textures.erase(it);
}

bool VulkanUiTextures::tex_update_from_device(uint64_t tex, const CaliperTensor& tensor, const uint32_t* lut, float vmin,
                                              float vmax) {
    const auto* t = tensor_target(tex);
    return t && tensors->update(*t, tensor, lut, vmin, vmax);
}

bool VulkanUiTextures::alloc_device_shared(uint64_t tex, uint64_t bytes, void** out) {
    const auto* t = tensor_target(tex);
    if (t && out) *out = tensors->allocate(*t, bytes);
    return t && out && *out;
}

uint64_t VulkanUiTextures::import_allocation(void* handle, uint64_t bytes) {
    return tensors->import_allocation(handle, bytes);
}

void VulkanUiTextures::release_allocation(uint64_t id) {
    tensors->release_allocation(id);
}

bool VulkanUiTextures::tex_update_from_imported(uint64_t tex, uint64_t allocation, uint64_t offset, const CaliperTensor& tensor,
                                                int32_t colormap, float vmin, float vmax) {
    const auto* t = tensor_target(tex);
    return t && tensors->update_from(*t, allocation, offset, tensor, colormap, vmin, vmax);
}

void VulkanUiTextures::wait_last_update() {
    tensors->wait_last_update();
}

std::vector<std::pair<VkSemaphore, uint64_t>> VulkanUiTextures::take_waits() {
    return tensors->take_waits();
}

std::vector<uint8_t> VulkanUiTextures::debug_readback_rgba8(uint64_t id, int w, int h) {
    if (tensors) {
        auto pixels = tensors->read(id);
        if (pixels.size() == size_t(w) * h * 4) return pixels;
    }
    auto& g = *graphics;
    for (const auto& entry : textures) {
        const auto& t = entry.second;
        if ((id != t.id && id != t.handle.id) || w != t.width || h != t.height) continue;
        const auto read = g.read_texture(t.handle, 0, 0, uint32_t(w), uint32_t(h));
        if (!read) return {};
        const auto serial = g.last_use(t.handle);
        std::vector<uint8_t> out;
        if (!g.wait(serial) || g.submit_failure(serial, nullptr) || !g.take_readback(read, &out)) {
            g.release(read);
            return {};
        }
        return out;
    }
    return {};
}

VulkanUiTextures::Samples::iterator VulkanUiTextures::remove(Samples::iterator sample) {
    Dispatch dispatch(display);
    ImGui_ImplVulkan_RemoveTexture(reinterpret_cast<VkDescriptorSet>(sample->first));
    descriptors.erase(sample->second.view);
    return samples.erase(sample);
}

void VulkanUiTextures::forget(ImTextureData* tex) {
    tex->SetTexID(ImTextureID_Invalid);
    tex->BackendUserData = nullptr;
    tex->SetStatus(ImTextureStatus_Destroyed);
}

// Serves a request of ImGui for one of its textures, such as a page of the font atlas. The
// backend of ImGui waits for the whole queue after each upload, and the queue can hold a
// submission that waits for the model. An upload of the graphics layer has no wait.
void VulkanUiTextures::serve(ImTextureData* tex) {
    const auto pitch = uint32_t(tex->GetPitch());
    gpu::Texture page{uintptr_t(tex->BackendUserData)};
    if (tex->Status == ImTextureStatus_WantCreate) {
        page = graphics->create_texture({uint32_t(tex->Width), uint32_t(tex->Height), gpu::Format::RGBA8Unorm,
                                         gpu::kSampled | gpu::kCopyDstTex, "ImGui texture"});
        const bool written = page && graphics->write_texture(page, tex->GetPixels(), pitch);
        const auto id = written ? graphics->imgui_texture_id(page) : 0;
        if (!id) {
            const auto reason = graphics->last_error();
            if (page) graphics->release(page);
            throw std::runtime_error("No texture for ImGui. " + reason);
        }
        tex->SetTexID(id);
        tex->BackendUserData = reinterpret_cast<void*>(uintptr_t(page.id));
        tex->SetStatus(ImTextureStatus_OK);
    } else if (tex->Status == ImTextureStatus_WantUpdates) {
        const auto& area = tex->UpdateRect;
        if (!graphics->write_texture(page, area.x, area.y, area.w, area.h, tex->GetPixelsAt(area.x, area.y), pitch))
            throw std::runtime_error("No update of a texture of ImGui. " + graphics->last_error());
        tex->SetStatus(ImTextureStatus_OK);
    } else if (tex->Status == ImTextureStatus_WantDestroy && tex->UnusedFrames > 0) {
        graphics->release(page);  // the image stays until the last frame that drew it ends
        forget(tex);
    }
}

const VulkanTexture* VulkanUiTextures::tensor_target(uint64_t tex) const {
    const auto it = textures.find(tex);
    return it == textures.end() ? nullptr : &it->second;
}

}  // namespace caliper_host::linux_vk
