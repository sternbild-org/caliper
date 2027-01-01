#pragma once
// These helpers draw a box, text and a tooltip for the status bar, the panel headers and the launch log.
// The frame thread owns the active ImGui context. The helpers borrow the
// window's draw list, fonts and text. MeasuredText keeps a borrowed font pointer.

#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <string_view>

namespace caliper_alive {

inline ImU32 styled_col(ImU32 c) {
    return ImGui::GetColorU32(c);
}

inline void draw_box_1px(ImDrawList* dl, const ImRect& bb, ImU32 c) {
    const float x0 = std::floor(bb.Min.x);
    const float y0 = std::floor(bb.Min.y);
    const float x1 = std::floor(bb.Max.x);
    const float y1 = std::floor(bb.Max.y);
    if (x1 <= x0 || y1 <= y0) return;
    sternbild::rule_h(dl, x0, x1, y0, c);
    sternbild::rule_h(dl, x0, x1, y1 - 1.0f, c);
    sternbild::rule_v(dl, x0, y0 + 1.0f, y1 - 1.0f, c);
    sternbild::rule_v(dl, x1 - 1.0f, y0 + 1.0f, y1 - 1.0f, c);
}

struct MeasuredText {
    ImFont* font = nullptr;
    float font_size = 0.0f;
    ImVec2 size{0.0f, 0.0f};
};

inline MeasuredText measure_text(ImFont* face, float base_size, std::string_view text) {
    MeasuredText out;
    ImGui::PushFont(face, base_size);
    out.font = ImGui::GetFont();
    out.font_size = ImGui::GetFontSize();
    if (!text.empty()) {
        out.size = ImGui::CalcTextSize(text.data(), text.data() + text.size(), false);
    } else {
        out.size = ImVec2(0.0f, out.font_size);
    }
    ImGui::PopFont();
    return out;
}

inline void draw_text_sv(ImDrawList* dl,
                  ImFont* font,
                  float font_size,
                  ImVec2 pos,
                  ImU32 color,
                  std::string_view text) {
    if (!dl || text.empty()) return;
    dl->AddText(font,
                font_size,
                ImVec2(std::floor(pos.x), std::floor(pos.y)),
                styled_col(color),
                text.data(),
                text.data() + text.size());
}

inline void draw_tooltip_text(std::string_view text, ImU32 text_color, bool mono) {
    if (text.empty() || !ImGui::BeginItemTooltip()) return;
    ImFont* face = mono ? sternbild::fonts().mono : sternbild::fonts().ui;
    ImGui::PushFont(face, sternbild::font_size::ui_small);
    ImGui::PushStyleColor(ImGuiCol_Text, text_color);
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::EndTooltip();
}

}  // namespace caliper_alive
