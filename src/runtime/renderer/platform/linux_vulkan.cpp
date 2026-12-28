// Linux GLFW presentation and offscreen ImGui on the CUDA-matched device.
#include "runtime/renderer/linux_vulkan.h"

#include "compute/gfx/vulkan_backend.h"
#include "gpu/shaders/generated/programs_vulkan.h"
#include "runtime/loading/load_frame.h"
#include "runtime/loading/load_ui_textures.h"
#include "compute/device/device_adapter.h"
#include "runtime/renderer/linux_vulkan_targets.h"
#include "runtime/renderer/vulkan_display.h"
#include "runtime/renderer/vulkan_tensors.h"
#include "runtime/ui/frame_textures.h"

#include <caliper/services/tensor_bridge_v1_2.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_vulkan.h>
#include <imgui_internal.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace caliper_host {
namespace {
namespace gpu = caliper_gfx;
using linux_vk::check;
using linux_vk::kMaxFramesInFlight;
using linux_vk::Target;

// ImGui stores a single Vulkan texture on a shared font atlas. A canvas on
// the display thread borrows that device and queue, with its own gfx backend,
// render pass, draw buffers and ImGui descriptor pool.
struct Display {
    // Release the graphics device before the primary context leaves this thread.
    std::unique_ptr<caliper::device::Context> context;
    std::shared_ptr<gpu::VulkanDevice> device;

    void start(GLFWwindow* window, VkSurfaceKHR* surface) {
        std::string error;
        auto* adapter = caliper::device::select(caliper::device::Export::Stream, error);
        if (!adapter) throw std::runtime_error(error);
        if (!adapter->capabilities(0).registered_storage)
            throw std::runtime_error("The display requires registered shared storage.");
        context = adapter->activate(0, error);  // the display uses the framework default
        if (!context) throw std::runtime_error(error);
        device = make_vulkan_display(window, context->uuid, surface, &error);
        if (!device) throw std::runtime_error(error);
        // Reload even if a previous device had the same handle value.
        volkLoadDevice(device->device);
    }

    void bind() const {
        if (volkGetLoadedInstance() != device->instance) volkLoadInstanceOnly(device->instance);
        if (volkGetLoadedDevice() != device->device) volkLoadDevice(device->device);
    }
};

thread_local std::weak_ptr<Display> active_display;

// ImGui uses volk globals even though each graphics backend has a device
// table. Serialize their use across UI threads, including an independent
// canvas's device creation. Draw callbacks can reenter the texture bridge.
std::recursive_mutex dispatch_mutex;
std::weak_ptr<Display> window_display;

struct Dispatch {
    std::lock_guard<std::recursive_mutex> lock{dispatch_mutex};
    static inline thread_local const Display* current = nullptr;
    const Display* previous = current;
    explicit Dispatch(const Display* display = nullptr) {
        current = display;
        if (display) display->bind();
    }
    ~Dispatch() {
        current = previous;
        if (previous) previous->bind();
        else if (auto window = window_display.lock()) window->bind();
    }
};

// Private UI pieces can request a descriptor while their own ImGui context
// is current. Allocate it from the renderer that will replay the commands.
struct Context {
    ImGuiContext* saved = ImGui::GetCurrentContext();
    explicit Context(ImGuiContext* next) { ImGui::SetCurrentContext(next); }
    ~Context() { ImGui::SetCurrentContext(saved); }
};

struct Frame {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE;
    uint64_t serial = 0;
};

struct Sample {
    VkImageView view;
    VkImageLayout layout;
    std::shared_ptr<void> owner;
    uint64_t last_use = 0;
};

struct Readback {
    gpu::VulkanBuffer bytes;
    VkExtent2D size{};
    uint64_t serial = 0;

    bool prepare(gpu::VulkanDevice& device, VkExtent2D extent, std::string& error) {
        const VkDeviceSize needed = VkDeviceSize(extent.width) * extent.height * 4;
        if (bytes.size < needed &&
            !device.allocate(bytes, needed, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &error)) return false;
        size = extent;
        return true;
    }
};

struct Rendering {
    // The renderers of this thread. The owner of a shared font atlas is one of them.
    static inline thread_local std::unordered_map<ImGuiContext*, Rendering*> of_context;

    std::shared_ptr<Display> display;
    gpu::VulkanDevice& d;
    linux_vk::Targets targets;
    ImGuiContext* context = ImGui::GetCurrentContext();
    GLFWwindow* window;
    bool platform = false;
    bool backend = false;
    bool rebuild = false;
    uint32_t image_index = 0;
    std::array<Frame, kMaxFramesInFlight> frames{};
    uint64_t submitted = 0;
    uint64_t completed = 0;
    std::shared_ptr<gpu::Backend> graphics;
    std::unique_ptr<VulkanTensors> tensors;  // null: tensors copy through host memory
    std::unique_ptr<VulkanSlotRenderer> slots;
    std::unordered_map<VkImageView, uint64_t> descriptors;
    std::unordered_map<uint64_t, Sample> samples;
    std::unordered_map<uint64_t, VulkanTexture> textures;
    Readback readback;

    Rendering(std::shared_ptr<Display> owner, GLFWwindow* w, VkSurfaceKHR surface)
        : display(std::move(owner)), d(*display->device), targets(d), window(w) {
        targets.surface = surface;
        of_context.emplace(context, this);
    }

    ~Rendering() {
        Context current(context);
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
        if (backend) ImGui_ImplVulkan_Shutdown();
        if (platform) ImGui_ImplGlfw_Shutdown();
        for (auto& frame : frames) {
            if (frame.acquired) d.vk.vkDestroySemaphore(d.device, frame.acquired, nullptr);
            if (frame.fence) d.vk.vkDestroyFence(d.device, frame.fence, nullptr);
            if (frame.pool) d.vk.vkDestroyCommandPool(d.device, frame.pool, nullptr);
        }
    }

    void init(gpu::VulkanTextureSink& sink, int w, int h) {
        if (window && (!targets.surface || !d.vk.vkCreateSwapchainKHR || !d.vk.vkGetSwapchainImagesKHR ||
                       !d.vk.vkAcquireNextImageKHR || !d.vk.vkQueuePresentKHR || !d.vk.vkDestroySwapchainKHR))
            throw std::runtime_error("The Vulkan window needs a surface and VK_KHR_swapchain.");
        std::string error;
        graphics = gpu::make_vulkan_graphics(display->device, sink, &error);
        if (!graphics) throw std::runtime_error(error);
        std::string reason;
        tensors = VulkanTensors::create(display->device, *graphics, sink, reason);
        if (!tensors) std::fprintf(stderr, "[vulkan] Tensors copy through host memory. %s\n", reason.c_str());
        targets.init();
        if (window) glfwGetFramebufferSize(window, &w, &h);
        if (w > 0 && h > 0)
            rebuild = !targets.resize({uint32_t(w), uint32_t(h)}, window && !glfwGetWindowAttrib(window, GLFW_VISIBLE));
        if (!window && !readback.prepare(d, targets.extent, error)) throw std::runtime_error(error);

        for (auto& frame : frames) {
            VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            pool.queueFamilyIndex = d.family;
            pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
            check(d.vk.vkCreateCommandPool(d.device, &pool, nullptr, &frame.pool), "vkCreateCommandPool");
            VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            alloc.commandPool = frame.pool;
            alloc.commandBufferCount = 1;
            alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            check(d.vk.vkAllocateCommandBuffers(d.device, &alloc, &frame.command), "vkAllocateCommandBuffers");
            VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            check(d.vk.vkCreateFence(d.device, &fence, nullptr, &frame.fence), "vkCreateFence");
            if (!window) break;
            VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            check(d.vk.vkCreateSemaphore(d.device, &semaphore, nullptr, &frame.acquired), "vkCreateSemaphore");
        }
        if (window) {
            platform = ImGui_ImplGlfw_InitForVulkan(window, true);
            if (!platform) throw std::runtime_error("ImGui's GLFW backend did not start.");
        }
        ImGui_ImplVulkan_InitInfo info{};
        info.ApiVersion = VK_API_VERSION_1_1;
        info.Instance = d.instance;
        info.PhysicalDevice = d.physical;
        info.Device = d.device;
        info.QueueFamily = d.family;
        info.Queue = d.queue;
        // UiSceneHost keeps up to kMaxCachedSourceTextures in its display
        // cache. Reserve a desktop texture pool alongside those descriptors.
        constexpr uint32_t kMaxCachedSourceTextures = 2048;
        constexpr uint32_t kDesktopTextures = 256;  // vulkan_renderer_win.cpp
        info.DescriptorPoolSize = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE +
                                  kMaxCachedSourceTextures + kDesktopTextures;
        info.MinImageCount = linux_vk::kMinImageCount;
        // Each desktop submission can render both the instrument and the window.
        // The ImGui backend rotates its buffers on every render pass.
        info.ImageCount = window ? 2 * kMaxFramesInFlight : kMaxFramesInFlight;
        info.PipelineInfoMain.RenderPass = targets.pass;
        info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
        // Stop the backend at the failing call, before it uses the output handle.
        info.CheckVkResultFn = [](VkResult result) { check(result, "ImGui Vulkan backend"); };
        try {
            backend = ImGui_ImplVulkan_Init(&info);
        } catch (...) {
            backend = ImGui::GetIO().BackendRendererUserData != nullptr;
            throw;
        }
        if (!backend) throw std::runtime_error("ImGui's Vulkan backend did not start.");
    }

    Frame& next() { return frames[window ? submitted % frames.size() : 0]; }

    bool retire(Frame& frame, bool wait) {
        if (frame.serial <= completed) return true;
        const auto result = wait ? d.vk.vkWaitForFences(d.device, 1, &frame.fence, VK_TRUE, UINT64_MAX)
                                 : d.vk.vkGetFenceStatus(d.device, frame.fence);
        if (!wait && result == VK_NOT_READY) return false;
        check(result, wait ? "vkWaitForFences" : "vkGetFenceStatus");
        completed = frame.serial;
        return true;
    }

    auto remove(std::unordered_map<uint64_t, Sample>::iterator sample) {
        Dispatch dispatch(display.get());
        ImGui_ImplVulkan_RemoveTexture(reinterpret_cast<VkDescriptorSet>(sample->first));
        descriptors.erase(sample->second.view);
        return samples.erase(sample);
    }

    void collect() {
        graphics->poll();
        if (gpu::vulkan_device_lost(*graphics)) check(VK_ERROR_DEVICE_LOST, "Vulkan graphics");
        if (tensors) tensors->frames_ended(completed);
        // A scene or held replay may keep an ID long after its first sample.
        // Keep one owner here until both the client and the final UI read end.
        for (auto it = samples.begin(); it != samples.end();) {
            const auto& sample = it->second;
            if (sample.last_use <= completed && sample.owner.use_count() == 1) it = remove(it);
            else ++it;
        }
    }

    bool acquire() {
        const bool hidden = !glfwGetWindowAttrib(window, GLFW_VISIBLE);
        for (auto& frame : frames) retire(frame, hidden || &frame == &next());
        collect();
        int w = 0, h = 0;
        glfwGetFramebufferSize(window, &w, &h);
        if (w <= 0 || h <= 0) return false;
        if (rebuild || !targets.swapchain || targets.hidden != hidden || targets.requested.width != uint32_t(w) ||
            targets.requested.height != uint32_t(h)) {
            if (targets.swapchain) {
                check(d.vk.vkDeviceWaitIdle(d.device), "vkDeviceWaitIdle before swapchain replacement");
                completed = submitted;
            }
            Dispatch dispatch(display.get());
            rebuild = !targets.resize({uint32_t(w), uint32_t(h)}, hidden);
            if (rebuild) return false;
        }
        // Hidden and minimized surfaces need not make forward progress. Give
        // the host back its event loop if no image arrives in one tick.
        const auto result = targets.acquire(next().acquired, &image_index);
        if (result == VK_NOT_READY || result == VK_TIMEOUT) return false;
        rebuild = result == VK_SUBOPTIMAL_KHR || result == VK_ERROR_OUT_OF_DATE_KHR;
        if (result == VK_ERROR_OUT_OF_DATE_KHR) return false;
        if (result != VK_SUBOPTIMAL_KHR) check(result, "vkAcquireNextImageKHR");
        return true;
    }

    static void forget(ImTextureData* tex) {
        tex->SetTexID(ImTextureID_Invalid);
        tex->BackendUserData = nullptr;
        tex->SetStatus(ImTextureStatus_Destroyed);
    }

    // Serves a request of ImGui for one of its textures, such as a page of the font atlas. The
    // backend of ImGui waits for the whole queue after each upload, and the queue can hold a
    // submission that waits for the model. An upload of the graphics layer has no wait.
    void serve(ImTextureData* tex) {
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

    void draw(ImDrawData* data, VkCommandBuffer cmd) {
        Dispatch dispatch(display.get());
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
                        command.TexRef._TexID = tensors->draw(command.TexRef._TexID, submitted + 1);
        auto* textures = std::exchange(data->Textures, nullptr);  // serve() did each request of this draw
        ImGui_ImplVulkan_RenderDrawData(data, cmd);
        data->Textures = textures;
        // A replay can use the raw ID without another call to sample().
        for (const auto* list : data->CmdLists)
            for (const auto& command : list->CmdBuffer) {
                if (command.UserCallback) continue;
                auto it = samples.find(command.TexRef.GetTexID());
                if (it != samples.end()) it->second.last_use = submitted + 1;
            }
    }

    void submit(ImDrawData* data, bool copy, ImDrawData* page = nullptr) {
        if (gpu::vulkan_device_lost(*graphics)) check(VK_ERROR_DEVICE_LOST, "Vulkan graphics");
        auto& frame = next();
        auto cmd = frame.command;
        auto& vk = d.vk;
        const Target* acquired = window ? &targets.images[image_index] : nullptr;
        const bool via_color = !window || (copy && !page && !targets.direct_copy);
        const Target& target = via_color ? targets.color : *acquired;
        check(vk.vkResetCommandPool(d.device, frame.pool, 0), "vkResetCommandPool");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vk.vkBeginCommandBuffer(cmd, &begin), "vkBeginCommandBuffer");
        VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        pass.renderPass = targets.pass;
        pass.renderArea.extent = targets.extent;
        const VkClearValue clear{{{0.05f, 0.05f, 0.08f, 1.0f}}};  // C1 desktop background
        pass.clearValueCount = 1;
        pass.pClearValues = &clear;
        auto render = [&](const Target& output, ImDrawData* geometry) {
            pass.framebuffer = output.framebuffer;
            vk.vkCmdBeginRenderPass(cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);
            if (geometry) draw(geometry, cmd);
            vk.vkCmdEndRenderPass(cmd);
        };
        if (page) {
            targets.prepare_page();
            render(targets.color, page);
            targets.finish(cmd, targets.color, nullptr, readback.bytes.buffer);
        }
        render(target, data);
        targets.finish(cmd, target, acquired, copy && !page ? readback.bytes.buffer : VK_NULL_HANDLE);
        check(vk.vkEndCommandBuffer(cmd), "vkEndCommandBuffer");
        VkSubmitInfo work{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        work.commandBufferCount = 1;
        work.pCommandBuffers = &cmd;
        const VkPipelineStageFlags wait = via_color ? VK_PIPELINE_STAGE_TRANSFER_BIT
                                                     : VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        std::vector<VkSemaphore> waits, signals;
        std::vector<VkPipelineStageFlags> stages;
        std::vector<uint64_t> wait_values, signal_values;  // Vulkan ignores the values of the window's semaphores
        if (acquired) {
            waits.push_back(frame.acquired);
            stages.push_back(wait);
            wait_values.push_back(0);
            signals.push_back(acquired->present);
            signal_values.push_back(0);
        }
        VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
        if (tensors) {
            for (const auto& update : tensors->take_waits()) {
                waits.push_back(update.first);
                stages.push_back(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
                wait_values.push_back(update.second);
            }
            signals.push_back(tensors->frames());
            signal_values.push_back(submitted + 1);
            timeline.waitSemaphoreValueCount = uint32_t(wait_values.size());
            timeline.pWaitSemaphoreValues = wait_values.data();
            timeline.signalSemaphoreValueCount = uint32_t(signal_values.size());
            timeline.pSignalSemaphoreValues = signal_values.data();
            work.pNext = &timeline;
        }
        work.waitSemaphoreCount = uint32_t(waits.size());
        work.pWaitSemaphores = waits.data();
        work.pWaitDstStageMask = stages.data();
        work.signalSemaphoreCount = uint32_t(signals.size());
        work.pSignalSemaphores = signals.data();
        check(vk.vkResetFences(d.device, 1, &frame.fence), "vkResetFences");
        check(vk.vkQueueSubmit(d.queue, 1, &work, frame.fence), "vkQueueSubmit");
        frame.serial = ++submitted;
        if (copy) readback.serial = submitted;
        if (window && data && caliper_load::file) load_frame().submitted(ImGui::GetFrameCount());
    }

    void present() {
        VkPresentInfoKHR info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        info.waitSemaphoreCount = 1;
        info.pWaitSemaphores = &targets.images[image_index].present;
        info.swapchainCount = 1;
        info.pSwapchains = &targets.swapchain;
        info.pImageIndices = &image_index;
        const auto result = d.vk.vkQueuePresentKHR(d.queue, &info);
        if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
            rebuild = true;
            // An out-of-date present never displayed this copy. Leave its
            // request armed. Swapchain replacement drains the write first.
            if (result == VK_ERROR_OUT_OF_DATE_KHR && readback.serial == submitted)
                readback.serial = 0;
        } else {
            check(result, "vkQueuePresentKHR");
        }
    }
};

class Renderer final : public LinuxVulkanRenderer {
public:
    ~Renderer() override { shutdown(); }
    const char* name() const override { return "vulkan"; }
    void window_hints() override { glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API); }

    bool init(GLFWwindow* window) override {
        if (forced_start_failure()) return false;
        if (!window) return start_failed("No GLFW window.");
        if (!glfwVulkanSupported()) return start_failed("GLFW finds no Vulkan support.");
        return start(window, 0, 0);
    }

    bool canvas_init(void*, CanvasMode mode, int w, int h) override {
        if (forced_start_failure()) return false;
        if (mode != CANVAS_OFFSCREEN) return start_failed("Linux supports only offscreen canvas attachment.");
        if (w <= 0 || h <= 0) return start_failed("The canvas size is not positive.");
        return start(nullptr, w, h);
    }

    void shutdown() override {
        if (!r_) return;
        const auto& d = r_->d;
        const auto result = d.vk.vkDeviceWaitIdle(d.device);
        Dispatch dispatch(r_->display.get());
        if (r_->window && window_display.lock() == r_->display) window_display.reset();
        if (capture_ == WindowCapture::Pending) {
            capture_failure_ = "The window closed before capture completed.";
            capture_ = WindowCapture::Failed;
        }
        if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST) {
            // Match VulkanSlotFrame. Unconfirmed GPU reads must keep their
            // descriptors, claims, CUDA storage and device until process exit.
            std::fprintf(stderr, "[vulkan] Cannot confirm UI retirement (%d). Resources remain retained.\n",
                         int(result));
            Context current(r_->context);
            // GLFW shutdown invokes the viewport's renderer destructor.
            // Detach it without freeing the unconfirmed draw buffers.
            ImGui::GetPlatformIO().ClearRendererHandlers();
            ImGui::GetMainViewport()->RendererUserData = nullptr;
            ImGui::GetIO().BackendRendererUserData = nullptr;
            if (r_->platform) ImGui_ImplGlfw_Shutdown();
            active_display.reset();
            r_.release();
            return;
        }
        if (result == VK_ERROR_DEVICE_LOST) stop("The Vulkan device was lost at shutdown.");
        end_texture_frame();
        r_.reset();
    }

    void canvas_shutdown() override { shutdown(); }
    void* native_device() const override { return r_ ? r_->d.device : nullptr; }
    void* native_queue() const override { return r_ ? r_->d.queue : nullptr; }
    const gpu::ProgramDesc* scene_programs() const override { return gpu::shaders::kVulkanPrograms; }
    gpu::Backend* gfx() override { return r_ ? r_->graphics.get() : nullptr; }

    std::shared_ptr<gpu::VulkanDevice> device() const override { return r_ ? r_->display->device : nullptr; }

    VulkanSlotRenderer* slots(std::string& error) override {
        error.clear();
        if (!r_ || !failure_.empty()) {
            error = r_ ? failure_ : "The Vulkan renderer has no device.";
            return nullptr;
        }
        if (!r_->slots)
            r_->slots = VulkanSlotRenderer::create(r_->display->device, *r_->display->context, error);
        return r_->slots.get();
    }

    uint64_t sample(VkImageView view, VkImageLayout layout, std::shared_ptr<void> image) override {
        if (!r_ || !view || !image || !failure_.empty()) return 0;
        const auto found = r_->descriptors.find(view);
        if (found != r_->descriptors.end()) {
            const auto& cached = r_->samples.at(found->second);
            return cached.layout == layout ? found->second : 0;
        }
        Dispatch dispatch(r_->display.get());
        Context current(r_->context);
        try {
            const auto set = ImGui_ImplVulkan_AddTexture(view, layout);
            if (!set) return 0;
            const auto id = reinterpret_cast<uint64_t>(set);
            r_->samples.emplace(id, Sample{view, layout, std::move(image)});
            r_->descriptors.emplace(view, id);
            return id;
        } catch (const std::exception& e) {
            stop(e.what());
            return 0;
        }
    }

    void release(uint64_t descriptor) override {
        if (!r_) return;
        const auto found = r_->samples.find(descriptor);
        if (found == r_->samples.end()) return;
        Context current(r_->context);
        r_->remove(found);
    }

    uint64_t tex_create_rgba8(int w, int h) override {
        if (!r_ || !failure_.empty() || w <= 0 || h <= 0) return 0;
        auto& g = *r_->graphics;
        const auto texture = g.create_texture({uint32_t(w), uint32_t(h), gpu::Format::RGBA8Unorm,
            gpu::kSampled | gpu::kStorageTex | gpu::kCopyDstTex | gpu::kCopySrcTex, "caliper.texture"});
        if (!texture) return 0;
        // The graphics backend clears an unwritten kCopyDstTex on first sample.
        const uint64_t id = g.imgui_texture_id(texture);
        if (!id) {
            g.release(texture);
            return 0;
        }
        r_->textures.emplace(texture.id, VulkanTexture{w, h, texture, id});
        return texture.id;
    }

    uint64_t tex_imtexture_id(uint64_t tex) override {
        if (!r_) return 0;
        const auto it = r_->textures.find(tex);
        return it == r_->textures.end() ? 0 : it->second.id;
    }

    bool tex_upload_rgba8(uint64_t tex, const void* data, int w, int h) override {
        if (!r_ || !data || !failure_.empty()) return false;
        const auto it = r_->textures.find(tex);
        if (it == r_->textures.end()) return false;
        const auto& t = it->second;
        // The gfx write hook records a refused upload on the image. Check
        // that the backend can sample this write before reporting success.
        if (w != t.width || h != t.height || !r_->graphics->write_texture(t.handle, data, uint32_t(w) * 4) ||
            r_->graphics->imgui_texture_id(t.handle) != t.id) return false;
        if (r_->tensors) r_->tensors->show_layer(t);
        return true;
    }

    void retire_texture(uint64_t tex) override {
        if (!r_) return;
        const auto it = r_->textures.find(tex);
        if (it == r_->textures.end()) return;
        if (r_->tensors) r_->tensors->retire(it->second);
        r_->graphics->release(it->second.handle);
        r_->textures.erase(it);
    }

    // Without a paired device the tensor bridge converts on the CPU.
    unsigned tensor_imports() const override { return paired() ? caliper::device::Export::SharedHandle : 0; }
    CaliperDeviceKind interop_device() const override { return paired() ? r_->tensors->device() : CALIPER_DEV_CPU; }
    bool honors_stream_ordered_handoff() const override { return paired(); }
    bool supports_external_import() const override { return paired(); }
    const char* last_device_path() const override {
        return paired() ? r_->tensors->last_path() : HostRenderer::last_device_path();
    }

    bool tex_update_from_device(uint64_t tex, const CaliperTensor& tensor, const uint32_t* lut, float vmin,
                                float vmax) override {
        const auto* t = tensor_target(tex);
        return t && r_->tensors->update(*t, tensor, lut, vmin, vmax);
    }

    bool alloc_device_shared(uint64_t tex, uint64_t bytes, void** out) override {
        const auto* t = tensor_target(tex);
        if (t && out) *out = r_->tensors->allocate(*t, bytes);
        return t && out && *out;
    }

    uint64_t import_external_allocation(void* handle, uint64_t bytes, uint32_t type) override {
        if (!paired() || !failure_.empty() || type != CALIPER_ALLOC_HANDLE_OPAQUE_FD) return 0;
        return r_->tensors->import_allocation(handle, bytes);
    }

    void retire_allocation(uint64_t id) override {
        if (paired()) r_->tensors->release_allocation(id);
    }

    bool tex_update_from_imported(uint64_t tex, uint64_t allocation, uint64_t offset, const CaliperTensor& tensor,
                                  int32_t colormap, float vmin, float vmax) override {
        const auto* t = tensor_target(tex);
        return t && r_->tensors->update_from(*t, allocation, offset, tensor, colormap, vmin, vmax);
    }

    void device_update_wait() override {
        if (paired()) r_->tensors->wait_last_update();
    }

    std::vector<uint8_t> debug_readback_rgba8(uint64_t id, int w, int h) override {
        if (!r_ || !failure_.empty()) return {};
        if (r_->tensors) {
            auto pixels = r_->tensors->read(id);
            if (pixels.size() == size_t(w) * h * 4) return pixels;
        }
        auto& g = *r_->graphics;
        for (const auto& entry : r_->textures) {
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

    void new_frame() override { new_frame_with_input({}); }
    FrameWaits frame_waits() const override { return waits_; }

    void new_frame_with_input(const std::function<void()>& input) override {
        begin_texture_frame();
        const auto begin = std::chrono::steady_clock::now();
        waits_.drawable = false;
        if (failure_.empty()) {
            try {
                waits_.drawable = r_->acquire();
                // ImGui ages textures by host frame. A skipped draw must not
                // let that clock overtake the last use of an atlas page.
                if (!waits_.drawable && r_->submitted != r_->completed)
                    r_->retire(r_->frames[(r_->submitted - 1) % r_->frames.size()], true);
            } catch (const std::exception& e) {
                stop(e.what());
            }
        }
        waits_.drawable_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - begin).count();
        ImGui_ImplVulkan_NewFrame();
        if (input) input();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
    }

    void render(int fb_w, int fb_h) override {
        FrameEnd end{*this};
        ImGui::Render();
        if (!waits_.drawable || !failure_.empty()) return;
        auto* data = ImGui::GetDrawData();
        const auto extent = r_->targets.extent;
        const bool drawable = fb_w > 0 && fb_h > 0 && data->DisplaySize.x > 0 && data->DisplaySize.y > 0;
        if (!drawable || uint32_t(fb_w) != r_->targets.requested.width ||
            uint32_t(fb_h) != r_->targets.requested.height)
            r_->rebuild = true;
        // GLFW can deliver a resize in the input callback, after acquisition.
        // Consume that acquire, but keep the host's logical coordinates intact.
        const auto scale = data->FramebufferScale;
        if (drawable && (uint32_t(fb_w) != extent.width || uint32_t(fb_h) != extent.height))
            data->FramebufferScale = ImVec2(extent.width / data->DisplaySize.x, extent.height / data->DisplaySize.y);
        try {
            bool copy = drawable && capture_ == WindowCapture::Pending && !r_->readback.serial;
            if (copy && !r_->readback.prepare(r_->d, extent, capture_failure_)) {
                capture_ = WindowCapture::Failed;
                copy = false;
            }
            r_->submit(drawable ? data : nullptr, copy, copy && page_draw_ ? page_draw_() : nullptr);
            r_->present();
        } catch (const std::exception& e) {
            stop(e.what());
        }
        data->FramebufferScale = scale;
    }

    bool window_capture_supported() const override { return r_ && r_->window; }

    bool window_capture_request(PageDraw page) override {
        if (!window_capture_supported() || capture_ != WindowCapture::None) return false;
        page_draw_ = std::move(page);
        capture_failure_ = failure_;
        capture_ = failure_.empty() ? WindowCapture::Pending : WindowCapture::Failed;
        r_->readback.serial = 0;
        return true;
    }

    WindowCapture window_capture_poll(std::vector<uint8_t>* rgba, int* w, int* h) override {
        if (capture_ == WindowCapture::None) return WindowCapture::None;
        if (capture_ == WindowCapture::Failed) return std::exchange(capture_, WindowCapture::None);
        auto& read = r_->readback;
        if (!read.serial) return WindowCapture::Armed;
        try {
            if (read.serial > r_->completed &&
                !r_->retire(r_->frames[(read.serial - 1) % r_->frames.size()], false))
                return WindowCapture::Pending;
        } catch (const std::exception& e) {
            stop(e.what());
            return std::exchange(capture_, WindowCapture::None);
        }
        capture_ = WindowCapture::None;
        if (!rgba || !w || !h || !read.bytes.mapped) {
            capture_failure_ = "The window readback has no destination or mapped buffer.";
            return WindowCapture::Failed;
        }
        *w = int(read.size.width);
        *h = int(read.size.height);
        const auto* src = static_cast<const uint8_t*>(read.bytes.mapped);
        const bool bgra = r_->targets.format == VK_FORMAT_B8G8R8A8_UNORM;
        rgba->resize(size_t(*w) * *h * 4);
        for (size_t i = 0; i < rgba->size(); i += 4) {
            (*rgba)[i] = src[i + (bgra ? 2 : 0)];
            (*rgba)[i + 1] = src[i + 1];
            (*rgba)[i + 2] = src[i + (bgra ? 0 : 2)];
            (*rgba)[i + 3] = 255;
        }
        return WindowCapture::Ready;
    }

    std::string window_capture_failure() const override { return capture_failure_; }

    void canvas_resize(int w, int h) override {
        if (!r_ || r_->window || w <= 0 || h <= 0 || !failure_.empty()) return;
        const auto old = r_->targets.extent;
        if (old.width == uint32_t(w) && old.height == uint32_t(h)) return;
        r_->readback.serial = 0;
        try {
            Dispatch dispatch(r_->display.get());
            r_->targets.resize({uint32_t(w), uint32_t(h)});
            std::string error;
            if (!r_->readback.prepare(r_->d, r_->targets.extent, error)) stop(error);
        } catch (const std::exception& e) {
            stop(e.what());
        }
    }

    void canvas_new_frame() override {
        begin_texture_frame();
        if (failure_.empty()) {
            try {
                r_->collect();
            } catch (const std::exception& e) {
                stop(e.what());
            }
        }
        // A panel request can precede the atlas owner's first NewFrame.
        // Initialize the shared atlas at the owner's current frame number.
        auto* atlas = ImGui::GetIO().Fonts;
        if (atlas->OwnerContext && atlas->OwnerContext != r_->context &&
            (!atlas->Builder || atlas->Builder->FrameCount < 0)) {
            Context owner(atlas->OwnerContext);
            ImFontAtlasUpdateNewFrame(atlas, ImGui::GetFrameCount(), true);
        }
        ImGui_ImplVulkan_NewFrame();
        ImGui::NewFrame();
    }

    void canvas_render() override {
        FrameEnd end{*this};
        ImGui::Render();
        if (!failure_.empty()) return;
        try {
            r_->submit(ImGui::GetDrawData(), true);
            // Match the desktop canvas contract. The owner can retire a
            // shared atlas page as soon as this canvas returns to it.
            r_->retire(r_->next(), true);
        } catch (const std::exception& e) {
            stop(e.what());
        }
    }

    bool canvas_read_pixels(uint8_t* dst, int stride) override {
        if (!r_ || r_->window || !dst || !failure_.empty() || !r_->readback.serial) return false;
        const auto& read = r_->readback;
        const int row = int(read.size.width) * 4;
        if (stride < row) return false;
        const auto* src = static_cast<const uint8_t*>(read.bytes.mapped);
        for (size_t y = 0; y < read.size.height; ++y)
            std::memcpy(dst + y * stride, src + y * row, row);
        return true;
    }

private:
    // CaliperApp drops the window and ImGui backend before it clears the
    // blueprint page. The page still releases handles on the borrowed backend
    // during that last step. The renderer itself outlives the page.
    std::shared_ptr<gpu::Backend> window_graphics_;
    std::unique_ptr<Rendering> r_;
    FrameWaits waits_;
    PageDraw page_draw_;
    WindowCapture capture_ = WindowCapture::None;
    std::string failure_, capture_failure_;

    bool paired() const { return r_ && r_->tensors; }

    const VulkanTexture* tensor_target(uint64_t tex) const {
        if (!paired() || !failure_.empty()) return nullptr;
        const auto it = r_->textures.find(tex);
        return it == r_->textures.end() ? nullptr : &it->second;
    }

    bool start(GLFWwindow* window, int w, int h) {
        if (r_) return start_failed("This Vulkan renderer already started.");
        if (!ImGui::GetCurrentContext() || ImGui::GetIO().BackendRendererUserData)
            return start_failed("Vulkan needs an ImGui context without a renderer.");
        failure_.clear();
        capture_failure_.clear();
        capture_ = WindowCapture::None;
        Dispatch dispatch;
        try {
            VkSurfaceKHR surface = VK_NULL_HANDLE;
            auto display = active_display.lock();
            if (window || !display) {
                display = std::make_shared<Display>();
                display->start(window, &surface);
            }
            display->bind();
            r_ = std::make_unique<Rendering>(display, window, surface);
            r_->init(*this, w, h);
            active_display = display;
            if (window) {
                window_display = display;
                window_graphics_ = r_->graphics;
            }
            return true;
        } catch (const std::exception& e) {
            shutdown();
            if (auto active = active_display.lock()) active->bind();
            return start_failed(e.what());
        }
    }

    void stop(const std::string& reason) {
        if (!failure_.empty()) return;
        failure_ = reason;
        std::fprintf(stderr, "[vulkan] %s\n", failure_.c_str());
        if (capture_ == WindowCapture::Pending) {
            capture_ = WindowCapture::Failed;
            capture_failure_ = reason;
        }
    }
};

}  // namespace

std::unique_ptr<HostRenderer> make_vulkan_renderer() { return std::make_unique<Renderer>(); }

}  // namespace caliper_host
