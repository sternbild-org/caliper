// PointsPanel keeps the draw state of a live points view on the frame thread.
// Prepare sets the content and fits the camera before input. Render updates
// the selection and submits the target after input.
#pragma once

#include "runtime/live/live_point_pick.h"
#include "runtime/live/live_points_payload.h"

#include <cstdint>

struct CaliperCore;

namespace caliper_live_views {

struct View;

class PointsPanel {
public:
    void set_rotation(bool on) { auto_rotate = on; }
    bool rotating() const { return auto_rotate; }
    void set_depth(bool on) { depth_cues = on; dirty = true; }
    bool depth() const { return depth_cues; }
    void redraw() { dirty = true; }
    void camera_changed() { dirty = hover_dirty = true; }
    void request_fit() { fit_pending = true; }
    void payload_changed() { content_dirty = true; camera_changed(); }
    bool needs_fit() const { return fit_pending; }
    bool needs_redraw() const { return dirty; }

    bool needs_hover(float x, float y) const { return hover_dirty || x != hover_mx || y != hover_my; }
    void cache_hover(float x, float y, Pick hit, uint64_t stride);
    Pick hover() const { return {hover_idx, hover_sx, hover_sy}; }
    uint64_t stride() const { return hover_stride; }

    void fit(View& v, float aspect);
    void prepare(CaliperCore* core, View& v, PointsScene* sc, float aspect, uint32_t clear);
    // False if the last render-target draw failed.
    bool render(CaliperCore* core, View& v, PointsScene* sc, uint32_t clear);
    void release_selection(PointBuffers& buffers);

private:
    bool stage_selection(CaliperCore* core, View& v);
    void set_content(CaliperCore* core, View& v, PointsScene* sc, uint32_t clear);

    bool        fit_pending = true;
    // The rotate tool turns the view about the up axis. A drag stops the turn.
    bool        auto_rotate = false;
    bool        depth_cues = true;           // nearer points are larger and farther points are dimmer
    bool        dirty = true;                 // redraw the render target this frame
    // hover cache
    float       hover_mx = -1e30f, hover_my = -1e30f;
    int64_t     hover_idx = -1;
    float       hover_sx = 0.0f, hover_sy = 0.0f;
    bool        hover_dirty = true;
    uint64_t    hover_stride = 1;             // >1: hover searched a sample
    bool        draw_failed = false;          // last render-target draw was refused
    bool        content_dirty = true;         // the scene's batches need setting again
    uint64_t    content_sel = 0, content_updates = 0;   // the selection and update the batches show
    uint32_t    ground = 0;                   // the plot's clear colour the batches were set with
    PointsPayload sel_draw;               // the selected points' positions and aux
    bool        have_sel_draw = false;
    uint64_t    sel_draw_for = 0, sel_draw_updates = 0;   // selection version and updates of the copy
};

}  // namespace caliper_live_views
