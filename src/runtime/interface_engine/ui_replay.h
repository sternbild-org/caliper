// Captures the draw data of a UI piece for replay in another context.
#pragma once

#include "runtime/interface_engine/ui_slider_drag.h"
#include "runtime/ui/frame_textures.h"

#include <imgui_internal.h>

#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace caliper_ui {

struct UiPieceOverlay {
    ImRect rect;
    ImGuiWindowFlags flags = ImGuiWindowFlags_None;
};

struct UiPieceReplayData;

enum class UiPiecePopup { None, Measuring, Visible, Clipped };

// ImGui builds the final lists after the host finishes its draw. A capture
// needs the selected pieces and the origin of any split host list.
struct UiReplayCapture {
    bool active = false;
    std::unordered_set<const ImDrawList*> pieces;
    std::unordered_map<const ImDrawList*, const ImDrawList*> fragments;
    std::vector<const ImDrawList*> controls;
};

// The draw callbacks that only set the state of the renderer, such as the filter of the next images.
// An app without the builder does not link the interface engine, but its page capture needs this table.
enum class RendererOp { None, Reset, Nearest, Linear };
inline RendererOp renderer_op(const ImGuiPlatformIO& platform, ImDrawCallback callback) {
    if (!callback)
        return RendererOp::None;
    if (callback == platform.DrawCallback_ResetRenderState
#ifndef IMGUI_DISABLE_OBSOLETE_FUNCTIONS
        || callback == ImDrawCallback_ResetRenderState
#endif
    )
        return RendererOp::Reset;
    if (callback == platform.DrawCallback_SetSamplerNearest)
        return RendererOp::Nearest;
    if (callback == platform.DrawCallback_SetSamplerLinear)
        return RendererOp::Linear;
    return RendererOp::None;
}

class UiPieceReplay {
public:
    // Display controls sit above the piece and below the host popup windows.
    static ImDrawList* control_draw_list();
    static std::shared_ptr<UiReplayCapture> capture_draw_lists();

    // Track a private list whose vertex colors can change until the parent Render().
    // The token expires at the next private frame or context shutdown.
    static std::weak_ptr<const void> track_color_updates(ImDrawList* list);

    // Capture after Render() with the private context current. The frame keeps the scene
    // textures that its commands use.
    bool capture(ImGuiWindow* body, ImVec2 content_origin, ImGuiContext* destination,
                 const FrameTextures& scene_textures);
    bool valid() const { return bool(data_); }
    bool belongs_to(const ImGuiContext* destination) const;
    bool cacheable() const;
    bool retainable() const;
    void dismiss_popups() { popups_dismissed_ = true; }
    void dismiss_overlays() { popups_dismissed_ = overlays_dismissed_ = true; }
    // Project a published frame without access to a busy private context.
    UiPiecePopup recorded_popup(ImVec2 origin, const ImRect& clip, std::vector<UiPieceOverlay>& out) const;
    // Check whether this frame's destination atlas textures are ready.
    bool uploads_ready() const;
    void clear() {
        data_.reset();
        popups_dismissed_ = overlays_dismissed_ = false;
    }

    // A linked display reserves its place in the child list during layout.
    // Check every destination before installing any of the linked replays.
    struct Anchor {
        ImGuiWindow* window = nullptr;
        ImVec2 origin;
        ImRect clip, surface;
        int command = -1;
        bool selected = false;
        bool visible() const;
        void move_slider(UiSliderMotion slider) const;
    };
    static Anchor reserve(ImGuiWindow* window, ImVec2 origin, ImRect clip, ImRect surface);
    bool fits(const Anchor& anchor) const;
    void install(const Anchor& anchor) const;

    // Submit at the body anchor while the destination frame is open.
    bool replay(ImGuiWindow* anchor, ImVec2 content_origin, const ImRect& body_clip, const ImRect& surface_clip,
                UiSliderMotion slider = {}) const;

    // Append visible overlay bounds in paint order.
    void collect_overlays(ImVec2 content_origin, const ImRect& surface_clip, std::vector<UiPieceOverlay>& out) const;
    // Resolve the recorded popup against the private stack and the replay surface.
    UiPiecePopup project_popup(const ImGuiContext& piece, ImVec2 content_origin,
                               const ImRect& surface_clip, std::vector<UiPieceOverlay>& out);

private:
    std::shared_ptr<const UiPieceReplayData> data_;
    bool popups_dismissed_ = false;
    bool overlays_dismissed_ = false;
};

}  // namespace caliper_ui
