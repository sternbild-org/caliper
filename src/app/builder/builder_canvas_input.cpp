// A panel or palette press turns into a drag after the pointer moves.
#include "app/builder/builder_canvas_input.h"

#include "runtime/interface_engine/ui_input.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <utility>

namespace caliper_host {

void BuilderCanvasInput::press(DragPayload payload, float x, float y) {
    pressed_ = std::move(payload);
    press_x_ = x;
    press_y_ = y;
}

void BuilderCanvasInput::move_press(bool down, float x, float y, float scale) {
    if (drag_.kind != DragPayload::Kind::none) return;
    if (!down) {
        pressed_ = {};
        return;
    }
    const float dx = x - press_x_, dy = y - press_y_;
    const float threshold = std::round(6.0f * scale);
    if (dx * dx + dy * dy > threshold * threshold) drag_ = pressed_;
}

bool BuilderCanvasInput::tap(float x, float y, float scale) const {
    const float dx = x - press_x_, dy = y - press_y_;
    return dx * dx + dy * dy < 36.0f * scale * scale;
}

void BuilderCanvasInput::clear_drag() {
    drag_ = {};
    hit_ = {};
}

bool BuilderCanvasInput::cancel() {
    if (drag_.kind == DragPayload::Kind::none && pressed_.kind == DragPayload::Kind::none) return false;
    clear_drag();
    pressed_ = {};
    return true;
}

void BuilderCanvasInput::enter_graph() {
    clear_drag();
    dividing_ = false;
    divider_.clear();
    ratio_ = -1.0;
    pressed_ = {};
}

BuilderCanvasInput::Hover BuilderCanvasInput::update(const BlueprintLayout& lay, const BlueprintRect& canvas,
                                                     const BuilderPaneMetrics& m, float x, float y, float strip,
                                                     float scale, bool locked, const Actions& actions) {
    const ImVec2 mouse(x, y);
    const ImGuiIO& io = ImGui::GetIO();
    if (locked) {
        if (dividing_) {
            dividing_ = false;
            divider_.clear();
            actions.end_gesture();
        }
        if (drag_.kind == DragPayload::Kind::panel) {
            drag_ = {};
            hit_ = {};
        }
        if (pressed_.kind == DragPayload::Kind::panel) pressed_ = {};
    }
    const bool over_canvas = blueprint_rect_contains(canvas, mouse.x, mouse.y) &&
                             ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                             !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    const BlueprintLayoutSplit* grip = !locked && over_canvas && !dividing_ && drag_.kind == DragPayload::Kind::none
                                      ? hit_divider(lay, mouse.x, mouse.y, m)
                                      : nullptr;
    bool claimed = false;
    for (const auto& c : claims_) claimed |= blueprint_rect_contains(c, mouse.x, mouse.y);
    const std::string header =
        !locked && over_canvas && !grip && !claimed ? hit_header(lay, mouse.x, mouse.y, strip) : std::string();
    if (grip) ImGui::SetMouseCursor(grip->horizontal ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
    else if (!header.empty() && drag_.kind == DragPayload::Kind::none) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    const bool clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    const bool clicked_body = !clicked && io.MouseClicked[ImGuiMouseButton_Left] &&
        caliper_ui::UiPieceInput::owns_body_button_in(
            *ImGui::GetCurrentContext(), ImGuiMouseButton_Left, *ImGui::GetCurrentWindowRead());
    if (over_canvas && !claimed && (clicked || clicked_body)) {
        if (clicked && grip) {
            dividing_ = true;
            divider_ = grip->path;
            ratio_ = grip->ratio;
            actions.begin_gesture("ratio." + grip->path);
        } else {
            const std::string p = hit_panel(lay, mouse.x, mouse.y);
            actions.focus_panel(p);
            if (clicked && !header.empty()) {
                pressed_ = {};
                pressed_.kind = DragPayload::Kind::panel;
                pressed_.panel = header;
                press_x_ = mouse.x;
                press_y_ = mouse.y;
            }
        }
    }
    if (dividing_) {
        const BlueprintLayoutSplit* s = nullptr;
        for (const auto& x : lay.splits)
            if (x.path == divider_) s = &x;
        if (!s || !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            dividing_ = false;
            divider_.clear();
            actions.end_gesture();
        } else {
            ImGui::SetMouseCursor(s->horizontal ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
            const double r = divider_ratio(*s, mouse.x, mouse.y);
            if (std::fabs(r - ratio_) > 1e-9) {
                ratio_ = r;
                actions.set_ratio(divider_, r);
            }
        }
    }

    if (pressed_.kind != DragPayload::Kind::none)
        move_press(ImGui::IsMouseDown(ImGuiMouseButton_Left), mouse.x, mouse.y, scale);
    if (drag_.kind != DragPayload::Kind::none) {
        const bool source = drag_.kind == DragPayload::Kind::source || drag_.kind == DragPayload::Kind::column;
        const DropHit probe = hit_drop(lay, canvas, mouse.x, mouse.y, 0, strip, m);
        const int slots = source && (probe.zone == DropZone::centre || probe.zone == DropZone::edge || probe.zone == DropZone::slot)
                              ? actions.slot_count(probe.panel)
                              : 0;
        hit_ = hit_drop(lay, canvas, mouse.x, mouse.y, slots, strip, m);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const DragPayload payload = drag_;
            const DropHit hit = hit_;
            drag_ = {};
            hit_ = {};
            pressed_ = {};
            if (hit.zone != DropZone::none) actions.drop(payload, hit);
        }
    }
    return {grip, header};
}

}  // namespace caliper_host
