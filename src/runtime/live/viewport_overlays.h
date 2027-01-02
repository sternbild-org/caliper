// Viewport overlays add scene notes, measurements and labels to the current draw list.
// The frame thread owns the view and the list. A missing projection omits its mark.
// The scene host draws the image and handles input.
#pragma once

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/live/scene_overlays.h"

#include <imgui.h>

namespace caliper_live_views {

class SceneView;

void draw_viewport_overlays(
    ImDrawList* dl,
    const SceneView& view,
    ImVec2 p0,
    ImVec2 p1,
    const caliper_ui::UiSceneOpts& opts,
    const caliper_ui::UiLookColors& look,
    PointLabelPositions* positions = nullptr);

}  // namespace caliper_live_views
