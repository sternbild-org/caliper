// The canvas keeps its bounds after close. Each image gets a new number across all canvases of the piece.
#include "runtime/interface_engine/ui_imgui_canvas.h"

#include <algorithm>

namespace caliper_ui {

ImRect ImGuiCanvas::open(const char* id, float w, float h, const ImRect& panel) {
    thread_.check();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    // ImGui requires both button dimensions to be positive.
    const float eff_w = std::max(1.0f, w <= 0.0f ? avail.x : w);
    const float eff_h = std::max(1.0f, h <= 0.0f ? avail.y : h);
    ImGui::InvisibleButton(
        id,
        ImVec2(eff_w, eff_h),
        ImGuiButtonFlags_MouseButtonLeft |
            ImGuiButtonFlags_MouseButtonRight |
            ImGuiButtonFlags_MouseButtonMiddle);
    bounds_ = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    clip_ = bounds_;
    clip_.ClipWith(panel);
    open_ = true;
    return bounds_;
}

void ImGuiCanvas::close() {
    thread_.check();
    open_ = false;
}

ImRect ImGuiCanvas::bounds() const {
    thread_.check();
    return bounds_;
}

ImRect ImGuiCanvas::clip() const {
    thread_.check();
    return clip_;
}

ImDrawList* ImGuiCanvas::draw_list() const {
    thread_.check();
    if (!open_ || clip_.Max.x <= clip_.Min.x || clip_.Max.y <= clip_.Min.y)
        return nullptr;
    return ImGui::GetWindowDrawList();
}

void ImGuiCanvas::push_clip(ImDrawList& list) const {
    thread_.check();
    list.PushClipRect(clip_.Min, clip_.Max, true);
}

std::size_t ImGuiCanvas::next_image() {
    thread_.check();
    return image_count_++;
}

}  // namespace caliper_ui
