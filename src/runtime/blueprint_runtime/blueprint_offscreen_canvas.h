// BlueprintOffscreen draws a blueprint into a canvas on the caller thread.
// It owns the renderer, textures and UI contexts. The caller supplies the draw operation.
// A failed creation or draw reports the reason through the caller's string.
//
// A canvas shares the current context's font atlas when one exists. Otherwise it
// loads the house faces into its own atlas. Each thread can have one such owner.
// Each call restores the contexts of the caller.
#pragma once

#include "runtime/blueprint_runtime/blueprint_runtime.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct ImGuiContext;
struct ImPlotContext;
struct ImPlot3DContext;

namespace caliper_host {

class HostRenderer;

class BlueprintOffscreen {
public:
    // A canvas of w x h pixels, or null with the reason (no GPU, no canvas).
    static std::unique_ptr<BlueprintOffscreen> create(int width, int height, float text_scale, std::string* why);
    ~BlueprintOffscreen();
    BlueprintOffscreen(const BlueprintOffscreen&) = delete;
    BlueprintOffscreen& operator=(const BlueprintOffscreen&) = delete;

    int width() const { return w_; }
    int height() const { return h_; }
    const char* renderer_name() const;
    // A hosted core borrows the canvas renderer until the core closes.
    HostRenderer* renderer() const { return renderer_.get(); }
    // The renderer's device and command queue (id<MTLDevice> and id<MTLCommandQueue> on Metal), for
    // a test that makes its own backend of the graphics layer; null when it has none.
    void* native_device() const;
    void* native_queue() const;
    // Returns the graphics layer opener for this canvas. The caller owns the
    // Metal backend or borrows the canvas renderer's Vulkan backend on Linux.
    // For an unsupported renderer, the opener is empty. The canvas must outlive
    // the opener and its graphics resources.
    BlueprintRuntime::SceneLayer scene_layer() const;
    const BlueprintLook& look() const { return look_; }
    BlueprintTextures& textures() { return *textures_; }

    bool resize(int width, int height);

    // Draws `frames` frames, each calling `draw` with the canvas's area inside
    // a window that covers it, and reads the last one back as opaque RGBA8
    // rows, top row first. More than one frame lets plots settle their fit.
    bool render(int frames, const std::function<void(const ImRect& area)>& draw, std::vector<uint8_t>* rgba,
                std::string* why);

    // Draws one frame with custom `dt` (clamped to [0.001, 1.0]) and optional
    // ImGuiIO input injection queued immediately before ImGui::NewFrame().
    bool render_step(float dt, const std::function<void(ImGuiIO&)>& input,
                     const std::function<void(const ImRect& area)>& draw, std::vector<uint8_t>* rgba,
                     std::string* why);

    // Runs `fn` with this canvas's contexts current, and the caller's after.
    void with_context(const std::function<void()>& fn);

private:
    BlueprintOffscreen() = default;
    struct Saved;
    struct SceneHostHolder;
    std::unique_ptr<HostRenderer> renderer_;
    ImGuiContext* imgui_ = nullptr;
    ImPlotContext* implot_ = nullptr;
    ImPlot3DContext* implot3d_ = nullptr;
    std::unique_ptr<BlueprintTextures> textures_;
    std::unique_ptr<SceneHostHolder> scene_holder_;
    BlueprintLook look_;
    int w_ = 0, h_ = 0;
    bool canvas_ = false;
    // Each thread has one canvas whose atlas supplies the house faces.
    inline static thread_local BlueprintOffscreen* font_owner_ = nullptr;
    bool owns_fonts_ = false;   // loaded the house faces into its own atlas
};

}  // namespace caliper_host
