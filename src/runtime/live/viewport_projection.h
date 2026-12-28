// A viewport projection converts between scene coordinates and local pixels.
// The frame thread reads the scene once. Any thread can use the copy without the view.
// An invalid transform returns the pixel center or the origin at the requested depth.
#pragma once

#include "runtime/interface_engine/ui_render_owner.h"
#include "runtime/scene/camera.h"

#include <imgui.h>

#include <tuple>
#include <utility>

namespace caliper_live_views {

class SceneView;

class ViewportProjection final : public caliper_ui::UiPieceProjection {
public:
    ViewportProjection(const SceneView& view, bool has_pan_zoom_program, ImVec2 rmin, ImVec2 rmax, int fb_w, int fb_h);

    std::pair<float, float> world_to_pixels(double x, double y, double z) const override;
    std::tuple<double, double, double> pixels_to_world(float px, float py, double z) const override;

private:
    double w, h, eff_aspect;
    caliper_scene::ViewCamera cam;
    caliper_scene::Mat4 clip;
    bool valid;
};

// The frame thread also needs the clip matrix for picks and highlights.
bool compute_viewport_clip(
    const SceneView& view,
    const caliper_scene::ViewCamera& cam,
    bool has_pan_zoom_program,
    ImVec2 rmin,
    ImVec2 rmax,
    int fb_w,
    int fb_h,
    caliper_scene::Mat4* out_clip,
    double* out_panzoom_aspect);

}  // namespace caliper_live_views
