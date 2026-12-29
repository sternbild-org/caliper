// Read pointer input for one item on the piece thread.
// The caller lends the current frame and the surface geometry for each call.
// A gesture without an ImGui context has no valid position.
#pragma once

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_gestures.h"

#include <imgui.h>

namespace caliper_ui {

class ImGuiCanvas;
class ImGuiPlot;
class ImGuiScene;
class UiDrawSurface;

bool imgui_mouse_dragged_before_release(const ImGuiIO& io, int button);
UiCanvasInput capture_last_item_canvas_input(ImVec2 rmin, ImVec2 rmax);
UiCanvasInput capture_plot_canvas_input(ImVec2 rmin, ImVec2 rmax);
bool plot_is_hovered_zero_lag(const ImGuiPlot& plot);
UiGesturePointer imgui_gesture_pointer(
    const UiDrawSurface& surface, const ImGuiPlot& plot, const ImGuiScene& scene, const ImGuiCanvas& canvas);

}  // namespace caliper_ui
