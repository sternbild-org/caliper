// Each viewport owns click and hover requests on the frame thread.
// A click reaches the caller once. Hover data lasts until replacement or cancellation.
// The host owns camera gestures and lends the current projection inputs.
#pragma once

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/live/live_views_scene.h"
#include "runtime/scene/pick.h"

#include <imgui.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace caliper_live_views {

class SceneView;
class StagedMarks;

// These references are valid only during a call for the open viewport.
struct PickViewport {
    const StagedMarks& marks;
    const ProgramPaths& program_paths;
    const std::string& panel_id;
    ImVec2 rmin, rmax;
    int want_w, want_h;
    bool has_pan_zoom_program;
    bool is_3d;
    bool drag_down;
    bool gesture_captured_this_frame;
};

class ViewportPicks {
public:
    bool adopt_view_serial(std::uint64_t serial);
    bool has_pending_click() const;
    void cancel_pending_hover_pick(SceneView& view);
    void poll_pending_pick(SceneView& view, const PickViewport& viewport);
    bool try_immediate_staged_pick(
        const SceneView& view, const PickViewport& viewport, const caliper_ui::UiCanvasInput& canvas_inp);
    void request_gpu_pick(
        SceneView& view, const PickViewport& viewport, const caliper_ui::UiCanvasInput& canvas_inp);

    const auto& click() const { return frame_click_pick; }
    const auto& hover() const { return hover_pick; }
    void deliver(caliper_ui::UiSceneInput& out, bool used_gpu_pick);

private:
    enum class PickKind { None, Click, Hover };

    void request_pick_at(SceneView& view, PickKind kind, float mx_phys, float my_phys);
    caliper_ui::UiPickData build_entity_pick_data(
        const PickViewport& viewport, const SceneView& view,
        const caliper_scene::Hit& hit, bool* out_selectable) const;

    std::uint64_t view_serial = 0;
    PickKind pending_kind = PickKind::None;
    bool entity_pending = false;
    bool program_pending = false;
    std::uint64_t program_ticket = 0;
    float pick_x_phys = 0.0f;
    float pick_y_phys = 0.0f;
    std::optional<caliper_ui::UiPickData> entity_pick;
    bool entity_selectable = true;
    float entity_depth = 1.0f;
    std::optional<caliper_ui::UiPickData> program_pick;
    float program_depth = 1.0f;
    std::optional<caliper_ui::UiPickData> frame_click_pick;
    std::optional<caliper_ui::UiPickData> hover_pick;
    bool has_hover_attempt = false;
    std::chrono::steady_clock::time_point last_hover_request{};
};

}  // namespace caliper_live_views
