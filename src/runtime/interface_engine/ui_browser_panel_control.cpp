// A pointer targets the previous display. A named press targets the current display.
#include "runtime/interface_engine/ui_browser_panel_control.h"

#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_input.h"
#include "runtime/interface_engine/ui_replay.h"

#include <algorithm>
#include <cstdio>

namespace caliper_ui {

bool UiBrowserPanelControl::pressed() const {
    const auto& io = ImGui::GetIO();
    if (control_frame < 0 || ImGui::GetFrameCount() != control_frame + 1 ||
        !io.MouseClicked[ImGuiMouseButton_Left] || !button.Contains(io.MousePos)) return false;
    const auto* hovered = ImGui::GetCurrentContext()->HoveredWindow;
    if (hovered && (hovered->RootWindow->Flags & ImGuiWindowFlags_Popup)) return false;
    UiPieceInput::claim_control(*ImGui::GetCurrentContext());
    return true;
}

bool UiBrowserPanelControl::visible() const {
    return control_frame == ImGui::GetFrameCount();
}

void UiBrowserPanelControl::invalidate() {
    control_frame = -1;
}

UiWidgetRect UiBrowserPanelControl::draw(ImVec2 min, ImVec2 max, const UiLookColors& look, bool stopped,
                                         double elapsed_ms) {
    auto* list = UiPieceReplay::control_draw_list();
    const char* action = stopped ? "Restart" : "Stop";
    char status[80];
    if (stopped) std::snprintf(status, sizeof(status), "Stopped");
    else std::snprintf(status, sizeof(status), "Held  %.0f ms", elapsed_ms);
    const auto& style = ImGui::GetStyle();
    const float pad = style.FramePadding.x;
    const float height = ImGui::GetFrameHeight();
    const float width = ImGui::CalcTextSize(action).x + 2 * pad;
    const float left = std::max(min.x, max.x - width - pad);
    const float top = min.y + std::max(0.f, (std::min(max.y - min.y, height + 2 * pad) - height) / 2);
    button = ImRect(left, top, std::min(max.x, left + width), top + height);
    control_frame = ImGui::GetFrameCount();
    const float label = left - 2 * pad - ImGui::CalcTextSize(status).x;
    list->AddRectFilled({std::max(min.x, label - pad), top}, button.Max, look.plate | IM_COL32_A_MASK);
    if (label >= min.x) list->AddText({label, top + style.FramePadding.y}, look.text, status);
    list->AddRectFilled(button.Min, button.Max, look.accent, style.FrameRounding);
    list->AddText({left + pad, top + style.FramePadding.y}, look.deep, action);
    return {"button", action, {left, top, button.GetWidth(), height}};
}

}  // namespace caliper_ui
