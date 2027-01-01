// Linux GLFW presentation and offscreen ImGui on the CUDA-matched device.
#include "runtime/renderer/linux_vulkan.h"

#include "gpu/shaders/generated/programs_vulkan.h"
#include "runtime/renderer/linux_vulkan_targets.h"
#include "runtime/renderer/platform/vulkan_capture_request_linux.h"
#include "runtime/renderer/platform/vulkan_display_binding_linux.h"
#include "runtime/renderer/platform/vulkan_frame_readback_linux.h"
#include "runtime/renderer/platform/vulkan_frame_submission_linux.h"
#include "runtime/renderer/platform/vulkan_ui_textures_linux.h"
#include "runtime/renderer/platform/window_coverage_linux.h"

#include <caliper/services/tensor_bridge_v1_2.h>

#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_vulkan.h>
#include <imgui_internal.h>

#include <chrono>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace caliper_host {
namespace {
namespace gpu = caliper_gfx;
using linux_vk::check;
using linux_vk::Context;
using linux_vk::Dispatch;
using linux_vk::Display;
using linux_vk::kMaxFramesInFlight;

struct Rendering {
    // A window and its canvases share the device. Release the display last.
    std::shared_ptr<Display> display;
    gpu::VulkanDevice& d;
    linux_vk::VulkanFrameSubmission submission;
    // The host lends the context and window until shutdown.
    ImGuiContext* context = ImGui::GetCurrentContext();
    GLFWwindow* window;
    bool platform = false;
    bool backend = false;
    linux_vk::VulkanUiTextures ui;
    // The copy buffer must go before the targets and their device.
    linux_vk::VulkanFrameReadback readback;

    Rendering(std::shared_ptr<Display> owner, GLFWwindow* w, VkSurfaceKHR surface)
        : display(std::move(owner)), d(*display->device()), submission(d, w, surface), window(w) {
        ui.attach(display.get(), context);
    }

    ~Rendering() {
        Context current(context);
        ui.shutdown(backend);
        if (backend) ImGui_ImplVulkan_Shutdown();
        if (platform) ImGui_ImplGlfw_Shutdown();
        submission.shutdown();
    }

    void init(gpu::VulkanTextureSink& sink, int w, int h) {
        submission.check_surface();
        ui.init(sink);
        submission.init(w, h, readback);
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
        info.PipelineInfoMain.RenderPass = submission.pass();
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
        if (!start(window, 0, 0)) return false;
        gfx()->scenes->interactive = true;
        return true;
    }

    bool canvas_init(void*, CanvasMode mode, int w, int h) override {
        if (forced_start_failure()) return false;
        if (mode != CANVAS_OFFSCREEN) return start_failed("Linux supports only offscreen canvas attachment.");
        if (w <= 0 || h <= 0) return start_failed("The canvas size is not positive.");
        return start(nullptr, w, h);
    }

    void shutdown() override {
        if (!r_) return;
        if (auto* backend = gfx()) backend->scenes->compiler.reset();
        const auto& d = r_->d;
        const auto result = d.vk.vkDeviceWaitIdle(d.device);
        Dispatch dispatch(r_->display.get());
        if (r_->window) dispatch.forget_window(r_->display);
        capture_.fail_pending("The window closed before capture completed.");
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
            dispatch.forget_active();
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
    gpu::Backend* gfx() override { return r_ ? r_->ui.backend().get() : nullptr; }

    std::shared_ptr<gpu::VulkanDevice> device() const override { return r_ ? r_->display->device() : nullptr; }

    VulkanSlotRenderer* slots(std::string& error) override {
        error.clear();
        if (!r_ || !failure_.empty()) {
            error = r_ ? failure_ : "The Vulkan renderer has no device.";
            return nullptr;
        }
        return r_->ui.slot_renderer(error);
    }

    uint64_t sample(VkImageView view, VkImageLayout layout, std::shared_ptr<void> image) override {
        if (!r_ || !view || !image || !failure_.empty()) return 0;
        if (const auto cached = r_->ui.cached_id(view, layout)) return *cached;
        Dispatch dispatch(r_->display.get());
        Context current(r_->context);
        try {
            return r_->ui.add(view, layout, std::move(image));
        } catch (const std::exception& e) {
            stop(e.what());
            return 0;
        }
    }

    void release(uint64_t descriptor) override {
        if (!r_) return;
        r_->ui.release(descriptor);
    }

    uint64_t tex_create_rgba8(int w, int h) override {
        if (!r_ || !failure_.empty() || w <= 0 || h <= 0) return 0;
        return r_->ui.tex_create_rgba8(w, h);
    }

    uint64_t tex_imtexture_id(uint64_t tex) override {
        if (!r_) return 0;
        return r_->ui.tex_imtexture_id(tex);
    }

    bool tex_upload_rgba8(uint64_t tex, const void* data, int w, int h) override {
        if (!r_ || !data || !failure_.empty()) return false;
        return r_->ui.tex_upload_rgba8(tex, data, w, h);
    }

    void retire_texture(uint64_t tex) override {
        if (!r_) return;
        r_->ui.retire_texture(tex);
    }

    // Without a paired device the tensor bridge converts on the CPU.
    unsigned tensor_imports() const override { return paired() ? caliper::device::Export::SharedHandle : 0; }
    CaliperDeviceKind interop_device() const override { return paired() ? r_->ui.device() : CALIPER_DEV_CPU; }
    bool honors_stream_ordered_handoff() const override { return paired(); }
    bool supports_external_import() const override { return paired(); }
    const char* last_device_path() const override {
        return paired() ? r_->ui.last_path() : HostRenderer::last_device_path();
    }

    bool tex_update_from_device(uint64_t tex, const CaliperTensor& tensor, const uint32_t* lut, float vmin,
                                float vmax) override {
        return paired() && failure_.empty() && r_->ui.tex_update_from_device(tex, tensor, lut, vmin, vmax);
    }

    bool alloc_device_shared(uint64_t tex, uint64_t bytes, void** out) override {
        return paired() && failure_.empty() && r_->ui.alloc_device_shared(tex, bytes, out);
    }

    uint64_t import_external_allocation(void* handle, uint64_t bytes, uint32_t type) override {
        if (!paired() || !failure_.empty() || type != CALIPER_ALLOC_HANDLE_OPAQUE_FD) return 0;
        return r_->ui.import_allocation(handle, bytes);
    }

    void retire_allocation(uint64_t id) override {
        if (paired()) r_->ui.release_allocation(id);
    }

    bool tex_update_from_imported(uint64_t tex, uint64_t allocation, uint64_t offset, const CaliperTensor& tensor,
                                  int32_t colormap, float vmin, float vmax) override {
        return paired() && failure_.empty() &&
               r_->ui.tex_update_from_imported(tex, allocation, offset, tensor, colormap, vmin, vmax);
    }

    void device_update_wait() override {
        if (paired()) r_->ui.wait_last_update();
    }

    std::vector<uint8_t> debug_readback_rgba8(uint64_t id, int w, int h) override {
        if (!r_ || !failure_.empty()) return {};
        return r_->ui.debug_readback_rgba8(id, w, h);
    }

    void new_frame() override { new_frame_with_input({}); }
    FrameWaits frame_waits() const override {
        auto waits = waits_;
        waits.occluded = window_coverage(r_ ? r_->window : nullptr);
        return waits;
    }

    void new_frame_with_input(const std::function<void()>& input) override {
        begin_texture_frame();
        const auto begin = std::chrono::steady_clock::now();
        waits_.drawable = false;
        if (failure_.empty()) {
            try {
                waits_.drawable = r_->submission.acquire(r_->display.get(), r_->ui);
                // ImGui ages textures by host frame. A skipped draw must not
                // let that clock overtake the last use of an atlas page.
                if (!waits_.drawable) r_->submission.retire_last();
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
        const auto extent = r_->submission.extent();
        const bool drawable = fb_w > 0 && fb_h > 0 && data->DisplaySize.x > 0 && data->DisplaySize.y > 0;
        if (!drawable || uint32_t(fb_w) != r_->submission.requested().width ||
            uint32_t(fb_h) != r_->submission.requested().height)
            r_->submission.request_rebuild();
        // GLFW can deliver a resize in the input callback, after acquisition.
        // Consume that acquire, but keep the host's logical coordinates intact.
        const auto scale = data->FramebufferScale;
        if (drawable && (uint32_t(fb_w) != extent.width || uint32_t(fb_h) != extent.height))
            data->FramebufferScale = ImVec2(extent.width / data->DisplaySize.x, extent.height / data->DisplaySize.y);
        try {
            bool copy = drawable && capture_.pending() && !r_->readback.serial();
            if (copy) {
                std::string error;
                if (!r_->readback.prepare(r_->d, extent, error)) {
                    capture_.fail_pending(error);
                    copy = false;
                }
            }
            r_->submission.submit(r_->ui, r_->readback, drawable ? data : nullptr, copy,
                                  copy && page_draw_ ? page_draw_() : nullptr);
            r_->submission.present(r_->readback);
        } catch (const std::exception& e) {
            stop(e.what());
        }
        data->FramebufferScale = scale;
    }

    bool window_capture_supported() const override { return r_ && r_->window; }

    bool window_capture_request(PageDraw page) override {
        if (!window_capture_supported() || !capture_.idle()) return false;
        page_draw_ = std::move(page);
        capture_.begin(failure_);
        r_->readback.invalidate();
        return true;
    }

    WindowCapture window_capture_poll(std::vector<uint8_t>* rgba, int* w, int* h) override {
        if (capture_.idle()) return WindowCapture::None;
        if (!capture_.pending()) return capture_.take_failure();
        auto& read = r_->readback;
        if (!read.serial()) return WindowCapture::Armed;
        try {
            if (!r_->submission.poll_copy(read.serial())) return WindowCapture::Pending;
        } catch (const std::exception& e) {
            stop(e.what());
            return capture_.take_failure();
        }
        const auto result = capture_.finish(rgba && w && h && read.mapped());
        if (result == WindowCapture::Failed) return result;
        read.copy_window(r_->submission.format(), rgba, w, h);
        return result;
    }

    std::string window_capture_failure() const override { return capture_.failure(); }

    void canvas_resize(int w, int h) override {
        if (!r_ || r_->window || w <= 0 || h <= 0 || !failure_.empty()) return;
        const auto old = r_->submission.extent();
        if (old.width == uint32_t(w) && old.height == uint32_t(h)) return;
        r_->readback.invalidate();
        try {
            Dispatch dispatch(r_->display.get());
            r_->submission.resize_canvas({uint32_t(w), uint32_t(h)});
            std::string error;
            if (!r_->readback.prepare(r_->d, r_->submission.extent(), error)) stop(error);
        } catch (const std::exception& e) {
            stop(e.what());
        }
    }

    void canvas_new_frame() override {
        begin_texture_frame();
        if (failure_.empty()) {
            try {
                r_->ui.collect(r_->submission.completed_serial());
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

    void canvas_render() override { draw_canvas(nullptr); }

    VkRenderPass canvas_pass() const override { return r_ ? r_->submission.pass() : VK_NULL_HANDLE; }

    bool canvas_render_to(const CanvasTarget& target, std::string& error) override {
        draw_canvas(&target);
        error = failure_;
        return error.empty();
    }

    bool canvas_read_pixels(uint8_t* dst, int stride) override {
        if (!r_ || r_->window || !dst || !failure_.empty() || !r_->readback.serial()) return false;
        return r_->readback.copy_canvas(dst, stride);
    }

private:
    // CaliperApp drops the window and ImGui backend before it clears the
    // blueprint page. The page still releases handles on the borrowed backend
    // during that last step. The renderer itself outlives the page.
    std::shared_ptr<gpu::Backend> window_graphics_;
    std::unique_ptr<Rendering> r_;
    FrameWaits waits_;
    PageDraw page_draw_;
    linux_vk::VulkanCaptureRequest capture_;
    std::string failure_;

    bool paired() const { return r_ && r_->ui.paired(); }

    void draw_canvas(const CanvasTarget* into) {
        FrameEnd end{*this};
        ImGui::Render();
        if (!failure_.empty()) return;
        try {
            r_->submission.submit(r_->ui, r_->readback, ImGui::GetDrawData(), !into, nullptr, into);
            // Match the desktop canvas contract. The owner can retire a
            // shared atlas page as soon as this canvas returns to it.
            r_->submission.wait_canvas();
        } catch (const std::exception& e) {
            stop(e.what());
        }
    }

    bool start(GLFWwindow* window, int w, int h) {
        if (r_) return start_failed("This Vulkan renderer already started.");
        if (!ImGui::GetCurrentContext() || ImGui::GetIO().BackendRendererUserData)
            return start_failed("Vulkan needs an ImGui context without a renderer.");
        failure_.clear();
        capture_.reset();
        Dispatch dispatch;
        try {
            VkSurfaceKHR surface = VK_NULL_HANDLE;
            auto display = dispatch.active();
            if (window || !display) {
                display = std::make_shared<Display>();
                display->start(window, &surface);
            }
            display->bind();
            r_ = std::make_unique<Rendering>(display, window, surface);
            r_->init(*this, w, h);
            dispatch.publish(display, window != nullptr);
            if (window) window_graphics_ = r_->ui.backend();
            return true;
        } catch (const std::exception& e) {
            shutdown();
            if (auto active = dispatch.active()) active->bind();
            return start_failed(e.what());
        }
    }

    void stop(const std::string& reason) {
        if (!failure_.empty()) return;
        failure_ = reason;
        std::fprintf(stderr, "[vulkan] %s\n", failure_.c_str());
        capture_.fail_pending(reason);
    }
};

}  // namespace

std::unique_ptr<HostRenderer> make_vulkan_renderer() { return std::make_unique<Renderer>(); }

}  // namespace caliper_host
