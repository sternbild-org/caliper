// Panel surfaces also fit inside a piece viewport. Only the caller can report a page wait.
#pragma once
#include "core/load_stage.h"
#include "runtime/interface_engine/ui_imgui_look.h"
#include "runtime/loading/load_progress.h"
#include "runtime/ui/sternbild_theme.h"

#include <algorithm>
#include <cmath>

namespace caliper_ui {

inline void draw_wait_surface(ImDrawList* dl, ImVec2 rect_min, ImVec2 rect_max,
                              const caliper_host::LoadSurface& surface, const UiLookColors& look) {
    const float width = std::max(1.0f, std::min(360.0f, rect_max.x - rect_min.x - 32.0f));
    const float x = rect_min.x + (rect_max.x - rect_min.x - width) * 0.5f;
    const float y = rect_min.y + (rect_max.y - rect_min.y) * 0.5f - 36.0f;
    ImFont* font = look.ui_font ? look.ui_font : ImGui::GetFont();
    const float size = look.ui_size;
    const ImU32 ground = look.ground ? look.ground : sternbild::col::ground;
    const ImU32 text = look.text ? look.text : sternbild::col::parchment;
    const ImU32 secondary = look.secondary ? look.secondary : sternbild::col::secondary;
    dl->PushClipRect(rect_min, rect_max, true);
    dl->AddRectFilled(rect_min, rect_max, ground);
    dl->AddText(font, size, ImVec2(x, y), text, surface.title.c_str());

    if (!surface.stopped) {
        const ImVec2 start{x, y + 30}, end{x + width, y + 36};
        const ImU32 accent = look.accent ? look.accent : sternbild::col::bronze;
        dl->AddRectFilled(start, end, look.rule ? look.rule : sternbild::col::rule);
        const float clamped_fill = std::clamp(static_cast<float>(surface.fill), 0.0f, 1.0f);
        const float filled = x + width * clamped_fill;
        if (filled > x) dl->AddRectFilled(start, ImVec2(filled, end.y), accent);
        if (surface.activity) {
            // Keep the measured fill visible while the activity mark travels on its own track.
            const float offset = filled > x ? end.y - start.y : 0.0f;
            sternbild::activity_mark(dl, ImVec2(x, start.y + offset), ImVec2(end.x, end.y + offset),
                               accent, look.text_scale);
        }
    }
    dl->AddText(font, look.small_size, ImVec2(x, y + 48), secondary, surface.detail.c_str(), nullptr, width);
    dl->PopClipRect();
}

inline void draw_scene_wait(ImDrawList* dl, ImVec2 lo, ImVec2 hi, const UiLookColors& look, bool compiling) {
    caliper_host::LoadSurface surface;
    surface.title = caliper::source_gate_title({});
    surface.detail = compiling ? "Compiling shaders" : caliper::kRenderingFirstFrame;
    surface.activity = true;
    draw_wait_surface(dl, lo, hi, surface, look);
}

}  // namespace caliper_ui
