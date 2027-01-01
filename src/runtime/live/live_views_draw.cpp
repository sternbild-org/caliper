// live_views_draw.cpp: the windows of the typed live views (caliper/
// live_views.h), drawn by caliper_live_views_frame after the embed v1.2 views.
//
// Panel Chrome places each window and draws its header. The grid takes priority.
//
//   POINTS     a scene of the scene core drawn through the graphics layer
//              (live_points.h) into a target sized to the window's content
//              region (physical pixels; recreated when it drifts more than 8
//              px), redrawn from the imported payload buffers whenever the
//              payload, the camera or the size changed (zero-copy on the in-place
//              route: the GPU reads the producer's buffer). 3-D: a drag orbits, a right, middle, alt or
//              ctrl drag pans, the wheel zooms. 2-D: a drag pans, the wheel
//              zooms about the cursor. A double click or the F key fits the
//              camera to the points. Opaque points with depth test
//              in 3-D, so categorical colours stay exact under overlap. Hover:
//              nearest point under the cursor from the CPU-visible payload
//              (sampled above 256K points).
//   SCENE      live_scene_panel.cpp draws the scene and handles picks.
//   SERIES / HISTOGRAM  live_plots.cpp draws the numeric data and its selection.
//   HEATMAP / IMAGE  live_images.cpp draws the image in its tensor window.
//
// The gestures are the browser element's (sdk/js/views), in the app and in
// the browser alike, and only the plot area takes them, so a drag there never
// moves a floating window; its title bar still does.
//
// EVENTS. When the host set an event sink (set_event_sink: the browser does,
// and sends them to the producer), the selections, picks and hovers of the
// views leave as events with the browser element's details (wire protocol v3
// "Events"), in source indices through the snapshot's payload map: a
// shift-drag selects (points: a lasso, with alt a rectangle; heatmap and
// image: a block of cells; series: a range of steps; histogram: a range of
// bins), a shift-click clears the selection, a click picks, and hovers go out
// at most 30 times a second. Selected points draw over the others, which are
// dimmed. Without a sink a selection stays in the view.
#include "runtime/live/live_views_draw.h"
#include "runtime/embed/embed_core.h"
#include "runtime/interface_engine/ui_panel_surface.h"
#include "runtime/live/live_images.h"
#include "runtime/live/live_plots.h"
#include "runtime/live/live_panel_chrome.h"
#include "runtime/live/live_panel_store.h"
#include "runtime/live/live_panel_events.h"
#include "runtime/live/live_panel_gesture.h"
#include "runtime/live/live_point_selection.h"

#include "runtime/live/live_points.h"
#include "runtime/live/live_point_pick.h"
#include "runtime/live/live_points_box.h"
#include "runtime/live/live_points_panel.h"
#include "runtime/live/live_scene.h"
#include "runtime/live/live_views_scene.h"
#include "core/platform/mouse_latency.h"
#include "runtime/live/live_scene_panel.h"
#include "runtime/renderer/host_renderer.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <utility>
#include <vector>

using caliper_host::HostRenderer;

namespace caliper_live_views {

namespace {

// The points view as a camera press drives it (camera_drag.h): an orbit in 3-D, else a pan of a
// picture `view_height` points tall. The points view has no moved state.
struct PointsPress {
    using State = SceneCameraState;
    PointsScene& sc;
    View& v;
    float view_height = 1.0f;
    bool orbit = false;
    static bool same(const State& a, const State& b) { return same_camera(a.camera, b.camera); }
    State state() const { return {sc.camera(), false}; }
    void restore(const State& s) {
        sc.set_camera(s.camera);
        v.panel.camera_changed();
    }
    void move(float dx, float dy) {
        if (orbit) sc.orbit(dx, dy);
        else sc.pan(dx, dy, view_height);
        v.panel.camera_changed();
    }
};

// ---- points --------------------------------------------------------------
std::string point_detail(const View& v, int64_t i) {
    const caliper_live::PayloadAxis* ax = v.map.axes.empty() ? nullptr : &v.map.axes.back();
    return Detail().integer("index", i).integer("row_id", source_index(ax, i)).str();
}

void draw_points(CaliperCore* core, CaliperLiveViewsState* S, View& v) {
    HostRenderer* r = core->renderer.get();
    const bool open = begin_window(core, v, ImVec2(320.0f, 260.0f));
    if (!open) { ImGui::End(); return; }
    draw_header(core, S, v, kToolPause | (v.buffers.dimensions() == 3 ? kToolRotate : 0u));
    under_header(core, S, v);
    {
        char tel[160], line[220];
        telemetry(tel, sizeof tel, S, v);
        std::snprintf(line, sizeof line, "points N=%lld %d-D  %s", (long long)v.count, v.buffers.dimensions(), tel);
        debug_line(core, line);
    }
    PointsScene* sc = v.buffers.points_scene(core, nullptr);
    if (!sc) {
        const auto& holder = v.buffers.holder();
        ImGui::TextWrapped("%s", holder ? holder->notice.c_str() : "points cannot be drawn here");
        ImGui::End();
        return;
    }
    // The GPU time of the view's completed draws, for the frame statistics.
    const caliper_gfx::Stats st = sc->poll();
    if (st.gpu_ms > 0.0 && r) r->note_draw_gpu_ms(st.gpu_ms, st.gpu_submits);

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.x < 4.0f || avail.y < 4.0f) { ImGui::End(); return; }
    int want_w = std::clamp((int)(avail.x * core->scale), 1, kMaxTarget);
    int want_h = std::clamp((int)(avail.y * core->scale), 1, kMaxTarget);
    if (sc->has_target() && std::abs(want_w - (int)sc->width()) <= kHysteresisPx &&
        std::abs(want_h - (int)sc->height()) <= kHysteresisPx) {
        want_w = (int)sc->width();
        want_h = (int)sc->height();
    } else {
        v.count_target();   // a new render target this frame
        v.panel.camera_changed();
    }
    v.set_target_size(want_w, want_h);
    const float aspect = (float)v.tex_w / (float)v.tex_h;
    // The plot clears to the window's ground, as the browser's points view draws on its plate, so
    // the dimmed rest of a selection stays visible.
    const uint32_t clear = ImGui::GetColorU32(ImGuiCol_WindowBg) | 0xff000000u;
    const bool ev = true;
    v.panel.prepare(core, v, sc, aspect, clear);

    // ---- input (an invisible button owns the area so drags never move the window)
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##caliper.points", avail,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    ImGuiIO& io = ImGui::GetIO();
    // The browser element's gestures, in the app as in the browser; what
    // people do leaves only through an event sink (emit sends nothing without).
    const Gesture& g = v.gesture.state();
    const bool released = ev && v.gesture.track(io.MousePos, v.buffers.has_current() && v.buffers.current().pos_cpu, true);
    // The camera follows the pointer from the first point of motion after
    // the press, never while selecting, so a fast drag whose movement and
    // release land in one frame still moves it, and a press that ends as a
    // click puts back the camera of the press (camera_drag.h).
    const bool valid = ImGui::IsMousePosValid();
    PointsPress press_view{*sc, v, avail.y, v.buffers.dimensions() == 3 && !(g.button != 0 || g.alt || g.ctrl)};
    v.gesture.drive_camera(press_view, released);
    // Any drag stops the slow turn, which the page hears for its header toggle.
    if (v.panel.rotating() && (g.down || released) && g.moved) {
        v.panel.set_rotation(false);
        emit(S->events, v.name, "toggle", Detail().text("name", "rotate").flag("on", false).str());
    }
    // The slow turn waits while a button is held, so that a click's camera comes back as it was.
    if (v.panel.rotating() && v.buffers.dimensions() == 3 && v.buffers.has_current() && !g.down && !released) {
        sc->turn(double(std::min(io.DeltaTime, 0.1f) * kRotateRate));
        v.panel.camera_changed();
    }
    if (hovered && io.MouseWheel != 0.0f) {
        const float mx = (io.MousePos.x - p0.x) / avail.x * 2.0f - 1.0f;
        const float my = 1.0f - (io.MousePos.y - p0.y) / avail.y * 2.0f;
        v.gesture.change_camera(press_view, [&] {
            sc->zoom(io.MouseWheel, mx, my, aspect);
            v.panel.camera_changed();
        });
    }
    // F, or a double click on the points, fits the camera to them again; a click's release keeps
    // the fit (camera_press_change).
    if ((((hovered || ImGui::IsWindowFocused()) && ImGui::IsKeyPressed(ImGuiKey_F, false)) ||
         (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))) && v.buffers.has_current())
        v.gesture.change_camera(press_view, [&] { v.panel.fit(v, aspect); });

    float mvp[16];
    if (!sc->mvp((uint32_t)v.tex_w, (uint32_t)v.tex_h, mvp)) std::fill(mvp, mvp + 16, 0.0f);
    const float half_px = 0.5f * point_size_px(v.buffers.has_current() ? v.buffers.current().n : 0, core->scale) / core->scale + 1.0f;
    // The depth cues of 3-D points (PointsScene::cue_values): sizes relative to the size at the
    // camera's target, which hover and picks follow, and the points behind the target dimmed
    // towards the far side of the data's bounding sphere.
    sc->set_depth_cues(v.panel.depth());
    float att_ref = 0.0f, fade_w0 = 0.0f, fade_w1 = 0.0f;
    sc->cue_values(&att_ref, &fade_w0, &fade_w1);

    // ---- a finished gesture: a selection, a cleared selection or a pick
    if (released && v.buffers.has_current() && v.buffers.current().pos_cpu) {
        if (g.selecting && g.moved && g.lasso.size() >= 4) {
            std::vector<float> projected;
            project_points(v.buffers.current(), mvp, p0, avail, &projected);
            const caliper_live::PayloadAxis* ax = v.map.axes.empty() ? nullptr : &v.map.axes.back();
            auto detail = v.point_selection.select_polygon(projected, v.gesture.polygon(), ax);
            v.panel.redraw();
            emit(S->events, v.name, "select", std::move(detail));
        } else {
            if (g.selecting) {
                // A shift-click clears the selection, which an empty detail reports.
                if (v.point_selection.count()) emit(S->events, v.name, "select", "{}");
                v.point_selection.clear();
                v.panel.redraw();
            }
            if (!g.moved) {   // the point under the press, with the camera of the press
                uint64_t stride = 1;
                const ImVec2 origin = g.selecting ? ImVec2(g.x0, g.y0) : ImVec2(g.press.x0, g.press.y0);
                const Pick pk = pick_point(v.buffers.current(), mvp, p0, avail, origin, half_px, att_ref, 8.0f, &stride);
                if (pk.idx >= 0) emit(S->events, v.name, "pick", point_detail(v, pk.idx));
            }
        }
        v.gesture.clear_lasso();
    }
    if (released) v.gesture.end_selection();

    // ---- a linked selection: the points whose source row is a selected item,
    // recomputed for every new link and every new sample.
    if (ev && v.buffers.has_current() && v.link.refresh_points(v.updates)) {
        const caliper_live::PayloadAxis* ax = v.map.axes.empty() ? nullptr : &v.map.axes.back();
        v.point_selection.select_linked(v.buffers.current().n, v.link.items(), ax);
        v.panel.redraw();
    }
    if (!v.panel.render(core, v, sc, clear)) ImGui::TextUnformatted("points draw refused by the graphics layer (see log)");
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (sc->compiling() && !sc->imgui_texture()) {
        caliper_ui::draw_scene_wait(dl, p0, {p0.x + avail.x, p0.y + avail.y}, {}, true);
        ImGui::End();
        return;
    }
    // 3-D: the box's back layer under the points, its front layer over them.
    float bx[6];
    const bool boxed = v.buffers.dimensions() == 3 &&
        v.points_box.bounds(v.buffers.has_bounds() ? v.buffers.bounds() : nullptr,
                            v.buffers.has_current() ? &v.buffers.current() : nullptr, v.updates, bx);
    BoxFrame frame;
    BoxInk ink{};
    const caliper_scene::Orbit* orbit = std::get_if<caliper_scene::Orbit>(&sc->camera());
    if (boxed && orbit) {
        const caliper_scene::Vec3 e = caliper_scene::orbit_eye(*orbit);
        frame = box_frame(bx, V3{float(e.x), float(e.y), float(e.z)}, mvp, p0, avail);
        const bool house = !core->views_bare;
        const Look& L = S->look;
        // The browser element's inks on a page (sdk/js/views/box3d.ts), the host's in a window.
        const ImU32 rule = house ? L.rule : sternbild::col::plot_rule;
        ink.edge = rule;
        ink.tick = rule;
        ink.back = (rule & 0x00ffffffu) | (150u << 24);
        ink.grid = (rule & 0x00ffffffu) | (70u << 24);
        ink.text = house ? L.faint : sternbild::col::plot_faint;
        const float afs = core->views_bare ? 10.5f
                          : L.mono_size > 0.0f ? L.mono_size - 1.0f
                                               : std::max(10.5f, ImGui::GetFontSize() * 0.85f);
        ink.k = afs / 10.5f;
        ink.font = house ? L.mono : mono_face();
        ink.font_px = house ? afs : afs * kMonoEm;
        if (!ink.font) {
            ink.font = ImGui::GetFont();
            ink.font_px = ImGui::GetFontSize();
        }
        dl->PushClipRect(p0, ImVec2(p0.x + avail.x, p0.y + avail.y), true);
        draw_box_back(dl, frame, p0, avail, ink);
        dl->PopClipRect();
    }
    if (const uint64_t tex = sc->imgui_texture())
        dl->AddImage((ImTextureID)tex, p0, ImVec2(p0.x + avail.x, p0.y + avail.y));
    if (boxed && orbit) {
        dl->PushClipRect(p0, ImVec2(p0.x + avail.x, p0.y + avail.y), true);
        draw_box_front(dl, frame, p0, avail, ink, &v.box_labels);
        dl->PopClipRect();
    }

    // Where the data is: the area, and for 2-D the window of x and y it shows.
    if (const auto* pz = std::get_if<caliper_scene::PanZoom>(&sc->camera())) {
        v.report(p0, avail, {pz->center[0] - pz->half_height * aspect,
                             pz->center[0] + pz->half_height * aspect,
                             pz->center[1] - pz->half_height,
                             pz->center[1] + pz->half_height});
    } else {
        v.report(p0, avail);
    }
    // ---- the selection being drawn, and how many points are selected
    if (ev && g.down && g.selecting && g.lasso.size() >= 4) {
        dl->PushClipRect(p0, ImVec2(p0.x + avail.x, p0.y + avail.y), true);
        if (g.rect) {
            const ImVec2 a(std::min(g.lasso[0], g.lasso[2]), std::min(g.lasso[1], g.lasso[3]));
            const ImVec2 b(std::max(g.lasso[0], g.lasso[2]), std::max(g.lasso[1], g.lasso[3]));
            dl->AddRectFilled(a, b, kSelFill);
            dl->AddRect(a, b, kSelLine, 0.0f, 0, 1.0f);
        } else {
            std::vector<ImVec2> pts;
            for (size_t k = 0; k + 1 < g.lasso.size(); k += 2) pts.emplace_back(g.lasso[k], g.lasso[k + 1]);
            dl->AddPolyline(pts.data(), (int)pts.size(), kSelLine, ImDrawFlags_Closed, 1.0f);
        }
        dl->PopClipRect();
    }
    if (ev && v.point_selection.count()) {
        char t[48];
        std::snprintf(t, sizeof t, "%llu selected", (unsigned long long)v.point_selection.count());
        const ImVec2 ts = ImGui::CalcTextSize(t);
        dl->AddText(ImVec2(p0.x + avail.x - ts.x - 10.0f, p0.y + 8.0f), kSelText, t);
    }

    // ---- hover
    if (!(hovered && !active && v.buffers.has_current() && v.buffers.current().pos_cpu)) v.panel_events.set_hover_item(-1);
    if (hovered && !active && v.buffers.has_current()) {
        if (!v.buffers.current().pos_cpu) {
            ImGui::SetTooltip("hover unavailable: the payload buffer is not CPU-visible");
        } else {
            const ImVec2 m = io.MousePos;
            if (v.panel.needs_hover(m.x, m.y)) {
                uint64_t stride = 1;
                const Pick hit = pick_point(v.buffers.current(), mvp, p0, avail, m, half_px, att_ref, 8.0f, &stride);
                v.panel.cache_hover(m.x, m.y, hit, stride);
            }
            const auto hit = v.panel.hover();
            if (hit.idx >= 0 && (uint64_t)hit.idx < v.buffers.current().n) {
                const float* q = (const float*)v.buffers.current().pos_cpu + 3 * hit.idx;
                dl->AddCircle(ImVec2(hit.sx, hit.sy), 6.0f, sternbild::col::hover_ring, 0, 1.5f);
                char line[96] = "";
                if (v.buffers.current().aux && v.buffers.current().aux_cpu) {
                    const float a = ((const float*)v.buffers.current().aux_cpu)[hit.idx];
                    if (v.buffers.labels() > 0) std::snprintf(line, sizeof line, "\nlabel %.0f", a);
                    else std::snprintf(line, sizeof line, "\nvalue %.6g", a);
                }
                if (v.buffers.dimensions() == 3)
                    ImGui::SetTooltip("#%lld%s\n(%.5g, %.5g, %.5g)%s", (long long)hit.idx,
                                      v.panel.stride() > 1 ? " (sampled)" : "", q[0], q[1], q[2], line);
                else
                    ImGui::SetTooltip("#%lld%s\n(%.5g, %.5g)%s", (long long)hit.idx,
                                      v.panel.stride() > 1 ? " (sampled)" : "", q[0], q[1], line);
            }
            v.panel_events.set_hover_item(hit.idx);
            if (ev) {
                const int64_t i = hit.idx;
                v.panel_events.emit_hover(S->events, v.name, i, [&] { return point_detail(v, i); });
            }
        }
    } else if (ev && !active) {
        v.panel_events.leave();   // left the view: the same point hovered again is reported again
    }
    ImGui::End();
}

}  // namespace

// The browser's points view's sizes (sdk/js/views/points.ts, radius()), which the scene core
// keeps: the side of a point in logical px, from 7 for a few hundred points down to 3 past 50,000.
float point_size_px(uint64_t n, float scale) { return caliper_scene::default_point_size(n) * scale; }

bool points_mvp(const View& v, float out[16]) {
    const auto& holder = v.buffers.holder();
    const PointsScene* sc = holder ? holder->scene.get() : nullptr;
    return sc && v.tex_w > 0 && v.tex_h > 0 && sc->mvp((uint32_t)v.tex_w, (uint32_t)v.tex_h, out);
}

bool reset_view(CaliperCore* core, const char* name) {
    View* vp = core ? find(core, name) : nullptr;
    if (!vp) return false;
    CaliperLiveViewsState* S = core->live_views;
    View& v = *vp;
    switch (v.kind) {
        case CALIPER_LIVE_KIND_POINTS:
            // F or a double click: the camera fits the data's box again at the default angles, at
            // the next frame's aspect.
            v.panel.request_fit();
            if (v.panel.rotating()) {
                v.panel.set_rotation(false);
                emit(S->events, v.name, "toggle", Detail().text("name", "rotate").flag("on", false).str());
            }
            if (v.point_selection.count()) emit(S->events, v.name, "select", "{}");
            v.point_selection.clear();
            v.panel.camera_changed();
            break;
        case CALIPER_LIVE_KIND_SERIES:
        case CALIPER_LIVE_KIND_HISTOGRAM:
            // A double click: the axes follow the data again, on a linear scale.
            v.reset_plot(S->events, v.name);
            break;
        case CALIPER_LIVE_KIND_HEATMAP:
        case CALIPER_LIVE_KIND_IMAGE:
            // A double click: the image fits its area again.
            v.reset_image(S->events, v.name);
            break;
        case kKindScene:
            // The display menu's Reset view: the camera as the view opened, which fits the scene again.
            if (SceneView* sc = scene_view(v)) {
                sc->reset();
                if (sc->clear_selection()) emit(S->events, v.name, "select", "{}");
            }
            break;
        default:
            return false;
    }
    return true;
}

void draw_view(CaliperCore* core, CaliperLiveViewsState* S, View& v) {
    switch (v.kind) {
        case CALIPER_LIVE_KIND_HEATMAP:
        case CALIPER_LIVE_KIND_IMAGE:     Images::draw_texture_overlay(core, S, v); break;
        case CALIPER_LIVE_KIND_POINTS:    draw_points(core, S, v); break;
        case CALIPER_LIVE_KIND_SERIES:    Plots::draw_series(core, S, v); break;
        case CALIPER_LIVE_KIND_HISTOGRAM: Plots::draw_histogram(core, S, v); break;
        case kKindScene:                  draw_scene(core, S, v); break;
        default: break;
    }
}

}  // namespace caliper_live_views
