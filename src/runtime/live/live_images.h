// The image and heatmap panel tracks the visible cells and their source selection.
// The tensor view owns the texture. The panel ignores absent and raw views.
#pragma once

#include "runtime/live/live_panel_events.h"

#include <caliper/embed.h>

#include <cstdint>
#include <string>

struct CaliperLiveViewsState;

namespace caliper_live_views {

struct Gesture;
struct View;

// The frame thread keeps one image window and one cell selection per panel.
class Images {
public:
    static void select(View& v, int rows, int cols, const Gesture& drag, const EventSink& sink);
    static void draw_texture_overlay(CaliperCore* core, CaliperLiveViewsState* state, View& v);
    void reset_image(const EventSink& sink, const std::string& name);

    // The page and the input driver read the half-open bounds and payload size.
    int64_t sel_r0 = 0, sel_r1 = 0, sel_c0 = 0, sel_c1 = 0;
    int zoom_w = 0, zoom_h = 0;

private:
    void fit_image(double kx, double ky);
    int64_t sel_rows = 0, sel_cols = 0;
    bool zoom_fitted = true;
    // Cell at the center of the area and screen units per cell on each axis.
    double zoom_cx = 0.0, zoom_cy = 0.0, zoom_kx = 1.0, zoom_ky = 1.0;
};

}  // namespace caliper_live_views
