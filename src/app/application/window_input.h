// Convert pointer coordinates and zoom shortcuts between GLFW and ImGui.
// CaliperApp owns the state. The frame thread handles errors within the app.
#pragma once

#include "runtime/ui/sternbild_theme.h"
#include <cfloat>
#include <imgui.h>

void zoom_shortcuts(sternbild::DesktopZoom& zoom);

// GLFW reports window points. ImGui uses logical positions for all hit
// tests. Keep the original point between polls, even if the pointer stays
// still through several zoom changes. ImGui floors its copy each frame.
struct WindowPointer {
    ImVec2 native = ImVec2(-FLT_MAX, -FLT_MAX);
    ImVec2 units = ImVec2(1.0f, 1.0f);
    ImU32 next_event = 0;
    void before_poll(ImGuiIO& io);
    void before_frame(ImGuiContext& ctx, ImVec2 next);
    void after_frame(ImGuiContext& ctx);
};
