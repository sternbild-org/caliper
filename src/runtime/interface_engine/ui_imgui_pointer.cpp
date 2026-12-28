// Translate the current ImGui and ImPlot input into piece coordinates.
#include "runtime/interface_engine/ui_imgui_pointer.h"

#include "runtime/interface_engine/ui_draw_surface.h"
#include "runtime/interface_engine/ui_imgui_canvas.h"
#include "runtime/interface_engine/ui_imgui_plot.h"
#include "runtime/interface_engine/ui_imgui_scene.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <implot.h>
#include <implot_internal.h>

#include <algorithm>

namespace caliper_ui {

bool imgui_mouse_dragged_before_release(const ImGuiIO& io, int button) {
    if (button < 0 || button >= IM_ARRAYSIZE(io.MouseDragMaxDistanceSqr))
        return false;
    const float thresh = io.MouseDragThreshold;
    const float thresh_sq = thresh * thresh;
    if (io.MouseDragMaxDistanceSqr[button] >= thresh_sq)
        return true;
    if (ImGui::IsMousePosValid(&io.MousePos) && ImGui::IsMousePosValid(&io.MouseClickedPos[button])) {
        const float dx = io.MousePos.x - io.MouseClickedPos[button].x;
        const float dy = io.MousePos.y - io.MouseClickedPos[button].y;
        if (dx * dx + dy * dy >= thresh_sq)
            return true;
    }
    return false;
}

namespace {

UiCanvasInput capture_canvas_input_from_flags(
    ImVec2 rmin,
    ImVec2 /*rmax*/,
    bool hovered,
    bool active,
    bool activated,
    bool deactivated,
    bool owns_wheel_y,
    bool owns_wheel_x) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool valid_mouse = ImGui::IsMousePosValid(&io.MousePos);

    UiCanvasInput inp;
    inp.hovered = hovered;
    inp.active = active;
    inp.x = valid_mouse ? (io.MousePos.x - rmin.x) : 0.0f;
    inp.y = valid_mouse ? (io.MousePos.y - rmin.y) : 0.0f;
    inp.dx = (hovered || active || deactivated) ? io.MouseDelta.x : 0.0f;
    inp.dy = (hovered || active || deactivated) ? io.MouseDelta.y : 0.0f;

    if (active || deactivated) {
        ImGuiMouseButton btn = ImGuiMouseButton_Left;
        if (active) {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
                btn = ImGuiMouseButton_Left;
            else if (ImGui::IsMouseDown(ImGuiMouseButton_Right))
                btn = ImGuiMouseButton_Right;
            else if (ImGui::IsMouseDown(ImGuiMouseButton_Middle))
                btn = ImGuiMouseButton_Middle;
        } else {
            if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
                btn = ImGuiMouseButton_Left;
            else if (ImGui::IsMouseReleased(ImGuiMouseButton_Right))
                btn = ImGuiMouseButton_Right;
            else if (ImGui::IsMouseReleased(ImGuiMouseButton_Middle))
                btn = ImGuiMouseButton_Middle;
        }
        if (ImGui::IsMousePosValid(&io.MouseClickedPos[btn])) {
            inp.origin_x = io.MouseClickedPos[btn].x - rmin.x;
            inp.origin_y = io.MouseClickedPos[btn].y - rmin.y;
            if (valid_mouse) {
                inp.drag_x = io.MousePos.x - io.MouseClickedPos[btn].x;
                inp.drag_y = io.MousePos.y - io.MouseClickedPos[btn].y;
            }
        } else {
            inp.origin_x = inp.x;
            inp.origin_y = inp.y;
        }
    } else {
        inp.origin_x = inp.x;
        inp.origin_y = inp.y;
    }

    inp.wheel = (owns_wheel_y && (hovered || active)) ? io.MouseWheel : 0.0f;
    inp.wheel_x = (owns_wheel_x && (hovered || active)) ? io.MouseWheelH : 0.0f;

    inp.down.left = (hovered || active) && ImGui::IsMouseDown(ImGuiMouseButton_Left);
    inp.down.right = (hovered || active) && ImGui::IsMouseDown(ImGuiMouseButton_Right);
    inp.down.middle = (hovered || active) && ImGui::IsMouseDown(ImGuiMouseButton_Middle);

    const bool press_focus = hovered || active || activated;
    inp.pressed.left = press_focus && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    inp.pressed.right = press_focus && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
    inp.pressed.middle = press_focus && ImGui::IsMouseClicked(ImGuiMouseButton_Middle);

    inp.dragging = inp.down.left &&
        (inp.active || (inp.drag_x * inp.drag_x + inp.drag_y * inp.drag_y) > 0.0f);

    auto is_clicked = [&](ImGuiMouseButton btn) -> bool {
        return deactivated && hovered && ImGui::IsMouseReleased(btn) &&
               !imgui_mouse_dragged_before_release(io, btn);
    };
    inp.clicked.left = is_clicked(ImGuiMouseButton_Left);
    inp.clicked.right = is_clicked(ImGuiMouseButton_Right);
    inp.clicked.middle = is_clicked(ImGuiMouseButton_Middle);

    inp.double_clicked.left = hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    inp.double_clicked.right = hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Right);
    inp.double_clicked.middle = hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Middle);

    inp.released.left = (deactivated || hovered) && ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    inp.released.right = (deactivated || hovered) && ImGui::IsMouseReleased(ImGuiMouseButton_Right);
    inp.released.middle = (deactivated || hovered) && ImGui::IsMouseReleased(ImGuiMouseButton_Middle);

    inp.mods.ctrl = (io.KeyMods & ImGuiMod_Ctrl) != 0;
    inp.mods.shift = (io.KeyMods & ImGuiMod_Shift) != 0;
    inp.mods.alt = (io.KeyMods & ImGuiMod_Alt) != 0;
    inp.mods.super = (io.KeyMods & ImGuiMod_Super) != 0;
    return inp;
}

}  // namespace

UiCanvasInput capture_last_item_canvas_input(ImVec2 rmin, ImVec2 rmax) {
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const bool activated = ImGui::IsItemActivated();
    const bool deactivated = ImGui::IsItemDeactivated();
    const bool owns_wheel_y = ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    const bool owns_wheel_x = ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
    return capture_canvas_input_from_flags(
        rmin, rmax, hovered, active, activated, deactivated, owns_wheel_y, owns_wheel_x);
}

UiCanvasInput capture_plot_canvas_input(ImVec2 rmin, ImVec2 rmax) {
    const ImPlotContext* gp = ImPlot::GetCurrentContext();
    const ImPlotPlot* cur_plot = gp ? gp->CurrentPlot : nullptr;
    const ImGuiID plot_id = cur_plot ? cur_plot->ID : 0;
    const ImGuiContext* g = ImGui::GetCurrentContext();
    // ImPlot submits its plot rect with ImGuiButtonFlags_AllowOverlap, which defers
    // plot.Hovered by one frame on pointer entry even after ItemHoverable passes all
    // window/rect/occlusion checks and sets g->HoveredId = plot_id. Accepting
    // g->HoveredId == plot_id gives canvas.* inside plot.begin zero-frame hover latency
    // matching canvas.begin and scene.begin.
    const bool hovered = ImPlot::IsPlotHovered() || (plot_id != 0 && g && g->HoveredId == plot_id);
    const bool active = (plot_id != 0 && g && g->ActiveId == plot_id) || (cur_plot && cur_plot->Held);
    const bool activated =
        (plot_id != 0 && g && g->ActiveId == plot_id && g->ActiveIdPreviousFrame != plot_id);
    const bool deactivated =
        (plot_id != 0 && g && g->ActiveId != plot_id && g->ActiveIdPreviousFrame == plot_id);
    const bool owns_wheel = hovered || active;
    return capture_canvas_input_from_flags(
        rmin, rmax, hovered, active, activated, deactivated, owns_wheel, owns_wheel);
}

bool plot_is_hovered_zero_lag(const ImGuiPlot& plot) {
    if (!plot.active())
        return false;
    const ImPlotContext* gp = ImPlot::GetCurrentContext();
    const ImPlotPlot* cur_plot = gp ? gp->CurrentPlot : nullptr;
    const ImGuiID plot_id = cur_plot ? cur_plot->ID : 0;
    const ImGuiContext* g = ImGui::GetCurrentContext();
    const bool hovered = ImPlot::IsPlotHovered() || (plot_id != 0 && g && g->HoveredId == plot_id);
    if (!hovered)
        return false;
    const ImGuiIO& io = ImGui::GetIO();
    return ImGui::IsMousePosValid(&io.MousePos) &&
           io.MousePos.x >= plot.clip().Min.x && io.MousePos.x <= plot.clip().Max.x &&
           io.MousePos.y >= plot.clip().Min.y && io.MousePos.y <= plot.clip().Max.y;
}

UiGesturePointer imgui_gesture_pointer(
    const UiDrawSurface& surface, const ImGuiPlot& plot, const ImGuiScene& scene, const ImGuiCanvas& canvas) {
    UiGesturePointer ptr;
    if (!ImGui::GetCurrentContext())
        return ptr;
    const ImGuiIO& io = ImGui::GetIO();
    const bool valid_mouse = ImGui::IsMousePosValid(&io.MousePos);
    ptr.valid = valid_mouse;
    const UiCanvasInput input = surface.input();
    ptr.hovered = input.hovered;
    ptr.surface_active = input.active;

    ImVec2 origin(0.0f, 0.0f);
    ImVec2 rmin(0.0f, 0.0f);
    ImVec2 rmax(0.0f, 0.0f);
    if (surface.kind() == UiDrawSurface::Kind::Plot) {
        origin = plot.bounds().Min;
        rmin = plot.bounds().Min;
        rmax = plot.bounds().Max;
    } else if (surface.kind() == UiDrawSurface::Kind::Scene) {
        origin = scene.origin();
        rmin = scene.origin();
        rmax = ImVec2(scene.rect().x + scene.rect().w, scene.rect().y + scene.rect().h);
    } else {
        const ImRect bounds = canvas.bounds();
        rmin = bounds.Min;
        rmax = bounds.Max;
        origin = surface.legacy() ? ImVec2(0.0f, 0.0f) : bounds.Min;
    }

    if (valid_mouse) {
        ptr.screen_x = io.MousePos.x;
        ptr.screen_y = io.MousePos.y;
        ptr.local_x = io.MousePos.x - origin.x;
        ptr.local_y = io.MousePos.y - origin.y;
    }
    if (surface.kind() != UiDrawSurface::Kind::Canvas || !surface.legacy()) {
        ptr.surface_w = std::max(0.0f, rmax.x - rmin.x);
        ptr.surface_h = std::max(0.0f, rmax.y - rmin.y);
    }
    ptr.left_down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    ptr.left_pressed = input.pressed.left;
    ptr.left_released = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    ptr.right_down = ImGui::IsMouseDown(ImGuiMouseButton_Right);
    ptr.right_pressed = input.pressed.right;
    ptr.right_released = ImGui::IsMouseReleased(ImGuiMouseButton_Right);
    ptr.escape_pressed = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    return ptr;
}

}  // namespace caliper_ui
