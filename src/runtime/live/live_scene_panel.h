// The scene panel draws a scene and tracks the pending click and the last hover.
// The frame thread owns picks and label positions. The scene view owns the camera and the render target.
// A pending click blocks hover requests. A missed pick has no item to report.
#pragma once

#include "runtime/live/scene_overlays.h"

#include <caliper/embed.h>
#include <imgui.h>

#include <string>

struct CaliperLiveViewsState;

namespace caliper_live_views {

struct View;

// The scene and point targets share a size limit and resize tolerance.
constexpr int      kHysteresisPx = 8;
constexpr int      kMaxTarget = 8192;

// The frame thread keeps a click until its pick completes.
// The pointer position and the last hover text can refer to different picks.
class ScenePanel {
public:
    void click(bool pending);
    bool begin_hover(ImVec2 pointer, double time_ms);
    bool finish_pick();
    void set_hover(std::string text);
    const std::string& hover() const { return hover_; }
    PointLabelPositions& label_positions() { return label_positions_; }

private:
    bool click_ = false;
    double hover_ms_ = -1e9;
    ImVec2 pointer_ = {-1.0f, -1.0f};
    std::string hover_;
    PointLabelPositions label_positions_;
};

void draw_scene(CaliperCore* core, CaliperLiveViewsState* S, View& v);

}  // namespace caliper_live_views
