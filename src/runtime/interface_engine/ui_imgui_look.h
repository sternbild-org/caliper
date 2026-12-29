// Describe the fonts, sizes and colors of a piece on the caller's thread.
// The caller owns the values. Font pointers borrow the host atlas until its release.
// A missing face leaves a null pointer. The draw code selects the fallback.
#pragma once

#include <imgui.h>

namespace caliper_ui {

struct UiLookColors {
    ImFont* ui_font = nullptr;
    ImFont* mono_font = nullptr;
    float ui_size = 15.0f;
    float small_size = 13.0f;
    float mono_size = 13.0f;
    float text_scale = 1.0f;
    ImU32 ground = 0;
    ImU32 deep = 0;
    ImU32 plate = 0;
    ImU32 plate_hover = 0;
    ImU32 rule = 0;
    ImU32 rule_faint = 0;
    ImU32 text = 0;
    ImU32 secondary = 0;
    ImU32 faint = 0;
    ImU32 accent = 0;
    ImU32 line = 0;
    ImU32 flat_point = 0;
};

UiLookColors sternbild_ui_look();

}  // namespace caliper_ui
