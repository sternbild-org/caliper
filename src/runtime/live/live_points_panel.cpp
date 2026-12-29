// The frame thread updates the scene and the drawn selection for one panel.
// The panel retains the selection until its last draw retires. A failed draw
// returns false and preserves the notice until the next redraw.
#include "runtime/live/live_points_panel.h"

#include "runtime/embed/embed_core.h"
#include "runtime/live/live_panel_store.h"
#include "runtime/live/live_points.h"

#include <chrono>
#include <string>
#include <vector>

namespace caliper_live_views {

// The selected points' positions and aux, staged for the renderer, rebuilt
// when the selection or the payload changed. The one it replaces retires like
// a superseded payload.
bool PointsPanel::stage_selection(CaliperCore* core, View& v) {
    if (have_sel_draw && sel_draw_for == v.point_selection.version() && sel_draw_updates == v.updates)
        return true;
    if (have_sel_draw) v.buffers.retire(sel_draw);
    have_sel_draw = false;
    sel_draw = PointsPayload{};
    if (!v.buffers.current().pos_cpu || v.point_selection.flags().size() != v.buffers.current().n ||
        !v.point_selection.count()) return false;
    std::vector<float> pos, aux;
    pos.reserve(3 * v.point_selection.count());
    const float* P = (const float*)v.buffers.current().pos_cpu;
    const float* A = (const float*)v.buffers.current().aux_cpu;
    for (uint64_t i = 0; i < v.buffers.current().n; ++i) {
        if (!v.point_selection.flags()[i]) continue;
        pos.insert(pos.end(), P + 3 * i, P + 3 * i + 3);
        if (v.buffers.current().aux && A) aux.push_back(A[i]);
    }
    PointsPayload p;
    p.n = v.point_selection.count();
    std::string why;
    if (!v.buffers.stage_host(core, v.name, pos.data(), pos.size() * 4, &p.pos, &p.pos_cpu, &why)) return false;
    if (!aux.empty() && !v.buffers.stage_host(core, v.name, aux.data(), aux.size() * 4, &p.aux, &p.aux_cpu, &why)) {
        v.buffers.drop_payload(p);
        return false;
    }
    sel_draw = p;
    have_sel_draw = true;
    sel_draw_for = v.point_selection.version();
    sel_draw_updates = v.updates;
    return true;
}

// The scene's batches: the view's points, and the selected points over the dimmed rest.
void PointsPanel::set_content(CaliperCore* core, View& v, PointsScene* sc, uint32_t clear) {
    if (!v.buffers.has_current()) return;
    const bool sel = v.point_selection.count() && stage_selection(core, v) && have_sel_draw;
    const PointsArrays all = PointBuffers::arrays(v.buffers.current());
    const PointsArrays chosen = sel ? PointBuffers::arrays(sel_draw) : PointsArrays{};
    std::string why;
    if (!sc->set(all, sel ? &chosen : nullptr, v.buffers.look(clear), &why))
        core->log(1, "live: points '" + v.name + "': " + why);
    content_sel = sel ? v.point_selection.version() * 2 + 1 : 0;
    content_updates = v.updates;
    content_dirty = false;
    dirty = true;
}

void PointsPanel::prepare(CaliperCore* core, View& v, PointsScene* sc, float aspect, uint32_t clear) {
    if (clear != ground) {
        ground = clear;
        content_dirty = true;
        dirty = true;
    }
    if (content_dirty) set_content(core, v, sc, clear);
    if (fit_pending && v.buffers.has_current()) fit(v, aspect);
}

bool PointsPanel::render(CaliperCore* core, View& v, PointsScene* sc, uint32_t clear) {
    // A selection that changed changes the scene's batches.
    const uint64_t sel_key = v.point_selection.count() ? v.point_selection.version() * 2 + 1 : 0;
    if (v.buffers.has_current() && (sel_key != content_sel || content_updates != v.updates)) set_content(core, v, sc, clear);

    // ---- GPU: compile and submit when something changed
    // In 3-D the target's ground is transparent, so the box's back layer, drawn before the image,
    // shows behind the points; the dimmed rest of a selection is dimmed toward the window's ground.
    const uint32_t target_ground = v.buffers.dimensions() == 3 ? (clear & 0x00ffffffu) : clear;
    if (dirty) {
        const auto t0 = std::chrono::steady_clock::now();
        caliper_gfx::Serial serial = 0;
        std::string why;
        const bool ok = sc->render((uint32_t)v.tex_w, (uint32_t)v.tex_h, core->scale, target_ground, &serial, &why);
        v.count_redraw(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        if (ok && serial) {
            v.buffers.drawn(serial);
            if (have_sel_draw && content_sel) sel_draw.last_draw = serial;
        }
        if (!ok && !draw_failed) core->log(1, "live: points '" + v.name + "': " + why);
        // A refused draw is not retried every frame (it logs); a payload whose bytes are still on
        // their way back from the GPU draws again at the next frame.
        dirty = ok && sc->pending();
        draw_failed = !ok;
    }
    return !draw_failed;
}

void PointsPanel::fit(View& v, float aspect) {
    // The scene core's fit to the scene's bounds, at the default three-quarter view in 3-D, as every
    // renderer fits.
    const auto& holder = v.buffers.holder();
    if (holder && holder->scene) holder->scene->fit(aspect > 0.0f ? double(aspect) : 1.0);
    fit_pending = false;
    camera_changed();
}

void PointsPanel::release_selection(PointBuffers& buffers) {
    if (have_sel_draw) {
        buffers.release_imports(sel_draw);
        sel_draw = PointsPayload{};
    }
    have_sel_draw = false;
}

void PointsPanel::cache_hover(float x, float y, Pick hit, uint64_t stride) {
    hover_stride = stride;
    hover_idx = hit.idx;
    hover_sx = hit.sx;
    hover_sy = hit.sy;
    hover_mx = x;
    hover_my = y;
    hover_dirty = false;
}

}  // namespace caliper_live_views
