// Lay out live panel windows on the frame thread. The panel store owns their records.
// Window placement returns false when a view has no grid cell.
#pragma once

#include "runtime/live/live_panel_store.h"

namespace caliper_live_views {

// Each view with a window gets a cell in creation order. Audio has no window.
// The grid fills the host's work area or the canvas. It gives each cell at
// least kMinCell when space permits and updates when the area or windows change.
// A window the person moved, resized or docked keeps its own place.
void layout_views(CaliperCore* core);
// Around ImGui::Begin of view `name`'s window (the typed views' own windows
// and the v1.2 window a heatmap or image draws in): window_before sets the
// window's cell when the grid changed and returns false when the view has no
// cell (the caller places it itself); window_after notes a window the person
// moved, resized or docked.
bool window_before(CaliperCore* core, const std::string& name);
void window_after(CaliperCore* core, const std::string& name);
// The flags every view window takes: no collapse, and no focus when it
// appears, so a view that appears never takes a click from the page.
constexpr ImGuiWindowFlags kWindowFlags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoFocusOnAppearing;

}  // namespace caliper_live_views
