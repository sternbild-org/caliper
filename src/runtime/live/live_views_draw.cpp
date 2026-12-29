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
//   SERIES     ImPlot line over step index, min/max decimated above 8192
//              values, hover tooltip (step, value), latest value in text.
//   HISTOGRAM  ImPlot bars at bin centres, hover tooltip (bin range, count).
//              Both fit their axes to the data every frame while they follow
//              it; a drag or the wheel in the plot stops following and keeps
//              the view, and a double click follows again.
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
#include "runtime/live/live_images.h"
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
#include "runtime/live/scene_overlays.h"
#include "runtime/embed/render_stats.h"   // copy counters
#include "runtime/renderer/host_renderer.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <implot.h>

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

constexpr int      kHysteresisPx = 8;
constexpr int      kMaxTarget = 8192;
constexpr size_t   kSeriesRawMax = 8192;

// A bare view on a page (the browser element's plate): its plots' ticks in
// the element's 10.5 px mono, as the TypeScript views draw them. Returns
// whether a font was pushed (pop it after the plot).
bool push_page_ticks(const CaliperCore* core, const CaliperLiveViewsState* S) {
    if (!core->views_bare || !S->events) return false;
    ImFont* f = mono_face();
    if (!f) return false;
    ImGui::PushFont(f, 10.5f * kMonoEm);
    return true;
}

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
    v.tex_w = want_w;
    v.tex_h = want_h;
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

// ---- scene -----------------------------------------------------------------
// The scene view's offscreen target shown as an image, with the points view's
// camera gestures: a drag orbits (pans in a 2-D scene), a right, middle, alt or
// ctrl drag pans, the wheel zooms, and F or a double click fits. The view
// compiles and submits only when the scene, the camera or the size changed.
// In 3-D the header's segments, or the key U, switch the orbit between Y up
// and Z up (design/scenes.md, "The up-axis switch"); the header's display menu
// holds the scale bar's option and the reset. The scale bar is drawn here, over
// the picture, as overlay lines and text (scene/scale_bar.h).

// The scale bar in the bottom-right corner of the picture at p0 of `size`
// logical pixels: a bar kScaleBarThickness thick with end ticks kScaleBarTick
// tall, kScaleBarMargin in from the edges, its length above it in the small
// text, over a translucent band of the window's background. Returns the band.
ImRect draw_scale_bar(ImDrawList* dl, const Look& L, ImVec2 p0, ImVec2 size, const caliper_scene::ScaleBar& b) {
    const float th = (float)caliper_scene::kScaleBarThickness, tick = (float)caliper_scene::kScaleBarTick;
    const float x1 = std::floor(p0.x + size.x - (float)caliper_scene::kScaleBarMargin);
    const float y1 = std::floor(p0.y + size.y - (float)caliper_scene::kScaleBarMargin);
    const float x0 = std::round(x1 - (float)b.pixels);
    if (L.small_size > 0.0f) ImGui::PushFont(nullptr, L.small_size);
    const ImVec2 ts = ImGui::CalcTextSize(b.label.c_str());
    // Centred over the bar, and kept from passing the bar's right end.
    const float tx = std::floor(std::min(x1 - ts.x, (x0 + x1 - ts.x) * 0.5f));
    const float ty = std::floor(y1 - tick - 2.0f - ts.y);
    const ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
    const float pad = 4.0f;
    const ImRect band(ImVec2(std::min(x0, tx) - pad, ty - 2.0f), ImVec2(std::max(x1, tx + ts.x) + pad, y1 + pad));
    dl->AddRectFilled(band.Min, band.Max, ImGui::GetColorU32(ImVec4(bg.x, bg.y, bg.z, 0.6f)), 3.0f);
    dl->AddRectFilled(ImVec2(x0, y1 - th), ImVec2(x1, y1), L.text);
    dl->AddRectFilled(ImVec2(x0, y1 - tick), ImVec2(x0 + th, y1), L.text);
    dl->AddRectFilled(ImVec2(x1 - th, y1 - tick), ImVec2(x1, y1), L.text);
    dl->AddText(ImVec2(tx, ty), L.text, b.label.c_str());
    if (L.small_size > 0.0f) ImGui::PopFont();
    return band;
}
}  // namespace

void draw_scene(CaliperCore* core, CaliperLiveViewsState* S, View& v) {
    const bool open = begin_window(core, v, ImVec2(360.0f, 300.0f));
    if (!open) { ImGui::End(); return; }
    SceneView* sc = scene_view(v);
    const bool three_d = sc && sc->tree().space() == caliper_scene::Space::k3D;
    draw_header(core, S, v, kToolPause | (three_d ? kToolUp : 0u) | (sc ? kToolDisplay : 0u));
    if (sc && ImGui::BeginPopup(kSceneDisplayMenu)) {
        bool bar = sc->scale_bar_on();
        if (ImGui::MenuItem("Scale bar", nullptr, &bar)) sc->set_scale_bar(bar);
        if (ImGui::MenuItem("Reset view")) sc->reset();
        ImGui::EndPopup();
    }
    under_header(core, S, v);
    if (sc) {
        sc->poll();
        char tel[160], line[320];
        telemetry(tel, sizeof tel, S, v);
        const SceneCost& k = sc->cost();
        std::snprintf(line, sizeof line, "scene %s  compile %.3f ms  submit %.3f ms  %s", tel, k.compile_ms,
                      k.submit_ms, sc->camera_text().c_str());
        debug_line(core, line);
    }
    if (!sc) {
        ImGui::TextWrapped("%s", v.scene && !v.scene->notice.empty() ? v.scene->notice.c_str()
                                                                     : "this scene cannot be drawn here");
        ImGui::End();
        return;
    }
    if (!sc->notes().empty() && !core->views_bare) {
        const Look& L = S->look;
        const std::string t = fit_text(sc->notes().back(), ImGui::GetContentRegionAvail().x);
        ImGui::PushStyleColor(ImGuiCol_Text, L.faint);
        ImGui::TextUnformatted(t.c_str());
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered() && sc->notes().size() > 1) {
            std::string all;
            for (const std::string& n : sc->notes()) all += n + "\n";
            ImGui::SetTooltip("%s", all.c_str());
        }
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.x < 4.0f || avail.y < 4.0f) { ImGui::End(); return; }
    int want_w = std::clamp((int)(avail.x * core->scale), 1, kMaxTarget);
    int want_h = std::clamp((int)(avail.y * core->scale), 1, kMaxTarget);
    if (sc->has_target() && std::abs(want_w - (int)sc->width()) <= kHysteresisPx &&
        std::abs(want_h - (int)sc->height()) <= kHysteresisPx) {
        want_w = (int)sc->width();
        want_h = (int)sc->height();
    }

    // ---- input (an invisible button owns the area so drags never move the window)
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##caliper.scene", avail,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    ImGuiIO& io = ImGui::GetIO();
    const Gesture& g = v.gesture.state();
    // The points view's gestures: a shift-drag draws a lasso, with alt a rectangle; a shift-click
    // clears the selection; a click picks; a drag without shift orbits or pans.
    const bool released = v.gesture.track(io.MousePos, true, true);
    // The camera follows the pointer from the first point of motion after the press, as the points
    // view's does, and a press that ends as a click puts back the camera of the press before the
    // frame draws (camera_drag.h). The view's own fits, zooms and up switches during a press stay.
    const bool valid = ImGui::IsMousePosValid();
    ScenePress press_view{*sc, avail.y, g.button != 0 || g.alt || g.ctrl};
    v.gesture.drive_camera(press_view, released);
    if (hovered && io.MouseWheel != 0.0f) {
        const float mx = (io.MousePos.x - p0.x) / avail.x * 2.0f - 1.0f;
        const float my = 1.0f - (io.MousePos.y - p0.y) / avail.y * 2.0f;
        v.gesture.change_camera(press_view, [&] { sc->zoom(io.MouseWheel, mx, my, avail.x, avail.y); });
    }
    if (((hovered || ImGui::IsWindowFocused()) && ImGui::IsKeyPressed(ImGuiKey_F, false)) ||
        (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)))
        v.gesture.change_camera(press_view, [&] { sc->fit(); });
    // U steps through the header's up-axis segments.
    if ((hovered || ImGui::IsWindowFocused()) && ImGui::IsKeyPressed(ImGuiKey_U, false)) {
        const std::vector<caliper_scene::Axis> c = sc->up_choices();
        if (!c.empty()) {
            auto at = std::find(c.begin(), c.end(), sc->up_mode());
            v.gesture.change_camera(press_view,
                                [&] { sc->switch_up(at == c.end() || at + 1 == c.end() ? c.front() : *(at + 1)); });
        }
    }

    // ---- GPU: compile and submit when something changed (S->paused freezes the view: the
    // source holds its messages, so nothing changes but the camera)
    const uint32_t clear = ImGui::GetColorU32(ImGuiCol_WindowBg) | 0xff000000u;
    std::string why;
    const uint64_t uploaded = sc->counts().bytes_total;
    sc->set_entity_filter("", nullptr);   // the app's window draws every entity; a panel filters its own draws
    if (!sc->render((uint32_t)want_w, (uint32_t)want_h, core->scale, clear, &why)) sc->note(why);
    if (const uint64_t copied = sc->counts().bytes_total - uploaded)   // the class table's texture
        caliper_stats::note_copy(core, v.name, copied);
    v.tex_w = (int)sc->width();
    v.tex_h = (int)sc->height();
    v.set_target_count(sc->target_creates());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    draw_scene_image(*sc, *dl, p0, ImVec2(p0.x + avail.x, p0.y + avail.y));
    std::string bar_text;   // where the bar is, for the UI driver's `where` and the module's geometry
    v.set_scale_bar({}, {});
    std::vector<caliper_host::LabelRect> keep_clear;   // the view's own texts, which no label covers
    if (const caliper_scene::ScaleBar bar = sc->scale_bar(avail.x, avail.y); bar.visible) {
        const ImRect band = draw_scale_bar(dl, S->look, p0, avail, bar);
        keep_clear.push_back({band.Min.x, band.Min.y, band.Max.x, band.Max.y});
        char t[96];
        std::snprintf(t, sizeof t, " scale_bar %.2f %.2f %.2f %.2f", band.Min.x, band.Min.y, band.Max.x, band.Max.y);
        bar_text = t;
        v.set_scale_bar(band.Min, band.Max);
    }

    // ---- picks, hovers and selections (design/scenes.md, "Picking, hover and selection"). Picks run
    // the scene core's pick pass, asked only when the pointer moved or clicked; selections project
    // the CPU copies of the points and boxes. What people do leaves through the event sink.
    const float kx = sc->width() ? float(sc->width()) / avail.x : 1.0f, ky = sc->height() ? float(sc->height()) / avail.y : 1.0f;
    auto target_px = [&](float x, float y) { return ImVec2((x - p0.x) * kx, (y - p0.y) * ky); };
    if (released) {
        if (g.selecting && g.moved && g.lasso.size() >= 4) {
            std::vector<float> poly = v.gesture.polygon();
            for (size_t k = 0; k + 1 < poly.size(); k += 2) {
                const ImVec2 t = target_px(poly[k], poly[k + 1]);
                poly[k] = t.x;
                poly[k + 1] = t.y;
            }
            emit(S->events, v.name, "select", sc->select_polygon(poly));
        } else if (!g.moved && g.button == 0) {
            if (g.selecting && sc->clear_selection()) emit(S->events, v.name, "select", "{}");
            if (!g.selecting) {   // the item under the press, with the camera of the press
                const ImVec2 t = target_px(g.press.x0, g.press.y0);
                std::string why;
                v.scene_click = sc->request_pick(t.x, t.y, &why);
            }
        }
        v.gesture.clear_lasso();
        v.gesture.end_selection();
    }
    // A hover asks for a pick when the pointer moved over the picture, at most 30 times a second,
    // unless a click's pick is in flight; a still pointer asks nothing.
    const double t_ms = hover_time_ms();
    if (hovered && valid && !g.down && !v.scene_click && (io.MousePos.x != v.scene_hx || io.MousePos.y != v.scene_hy) &&
        t_ms - v.scene_hover_ms >= kHoverMs) {
        v.scene_hx = io.MousePos.x;
        v.scene_hy = io.MousePos.y;
        v.scene_hover_ms = t_ms;
        const ImVec2 t = target_px(io.MousePos.x, io.MousePos.y);
        std::string why;
        sc->request_pick(t.x, t.y, &why);
    }
    if (!hovered && !v.scene_hover.empty()) v.scene_hover.clear();
    caliper_scene::Hit hit;
    const caliper_scene::PickResult pr = sc->poll_pick(&hit);
    if (pr == caliper_scene::PickResult::Hit || pr == caliper_scene::PickResult::Miss ||
        pr == caliper_scene::PickResult::Dropped) {
        const bool click = v.scene_click;
        v.scene_click = false;
        const std::string detail = pr == caliper_scene::PickResult::Hit ? sc->pick_detail(hit) : std::string();
        if (click) {
            if (!detail.empty()) emit(S->events, v.name, "pick", detail);
        } else if (pr != caliper_scene::PickResult::Dropped) {
            const int64_t key = detail.empty() ? -1
                                               : (int64_t(hit.entity.index) << 40) ^ (int64_t(hit.primitive) << 36) ^
                                                     (int64_t(hit.part) << 33) ^ int64_t(hit.item);
            v.panel_events.set_hover_item(detail.empty() ? -1 : int64_t(hit.item));
            v.scene_hover = detail.empty() ? std::string()
                                           : sc->tree().path(hit.entity) + "  " + caliper_scene::primitive_name(hit.primitive) +
                                                 " " + std::to_string(hit.item);
            v.panel_events.emit_hover(S->events, v.name, key, [&] { return detail; });
        }
    }
    if (hovered && !v.scene_hover.empty() && !g.down) ImGui::SetTooltip("%s", v.scene_hover.c_str());
    // The lasso or rectangle being drawn, and how many items the highlight shows.
    if (g.down && g.selecting && g.lasso.size() >= 4) {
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
    if (sc->highlighted()) {
        char t[48];
        std::snprintf(t, sizeof t, "%llu selected", (unsigned long long)sc->highlighted());
        const ImVec2 ts = ImGui::CalcTextSize(t);
        const ImVec2 at(p0.x + avail.x - ts.x - 10.0f, p0.y + 8.0f);
        dl->AddText(at, kSelText, t);
        keep_clear.push_back({at.x - 2.0f, at.y - 2.0f, at.x + ts.x + 2.0f, at.y + ts.y + 2.0f});
    }

    // Labels: text over the picture at anchors the scene core projects, nearest first, at most
    // 512, placed without overlap (scene_overlays.h) and off the scale bar and the selection
    // count; a label without room shows as a dot.
    if (sc->width() && sc->height()) {
        const std::vector<caliper_scene::LabelAnchor> labels = sc->labels();
        caliper_live_views::SceneOverlayInput in;
        in.draw = dl;
        in.origin = p0;
        in.scale_x = avail.x / float(sc->width());
        in.scale_y = avail.y / float(sc->height());
        in.labels = &labels;
        in.ink = ImGui::GetColorU32(ImGuiCol_Text);
        in.shade = sternbild::col::shade(160);
        in.keep_clear = &keep_clear;
        dl->PushClipRect(p0, ImVec2(p0.x + avail.x, p0.y + avail.y), true);
        caliper_live_views::draw_scene_overlays(in);
        dl->PopClipRect();
    }

    // A right click that does not drag offers the scene's cameras to look through.
    if (released && !g.moved && g.button == ImGuiMouseButton_Right && hovered) ImGui::OpenPopup("##caliper.scene.cameras");
    if (ImGui::BeginPopup("##caliper.scene.cameras")) {
        if (ImGui::MenuItem("Orbit", nullptr, sc->looking_through().empty())) sc->look_through("", nullptr);
        const std::vector<std::string> cams = sc->cameras();
        if (cams.empty()) ImGui::TextDisabled("No camera to look through");
        for (const std::string& c : cams)
            if (ImGui::MenuItem(("Look through " + c).c_str(), nullptr, sc->looking_through() == c))
                sc->look_through(c, nullptr);
        ImGui::EndPopup();
    }

    v.report_scene(p0, avail, sc->camera_text() + bar_text);
    ImGui::End();
}

namespace {

// The axis flags of a plot: fit while following, never fit y on a log scale
// (setup_zoom does), and locked while a selection is dragged.
void plot_flags(const CaliperLiveViewsState* S, const View& v, ImPlotAxisFlags* xf, ImPlotAxisFlags* yf) {
    (void)S;
    const Gesture& g = v.gesture.state();
    const ImPlotAxisFlags lock = g.down && g.selecting ? ImPlotAxisFlags_Lock : 0;
    const ImPlotAxisFlags fit = v.follow ? ImPlotAxisFlags_AutoFit : 0;
    *xf = fit | lock;
    *yf = (v.log_y ? 0 : fit) | lock;
}

// A band over the plot's whole height from x = a to x = b (plot units).
void plot_band(double a, double b, bool fill) {
    const ImPlotRect lim = ImPlot::GetPlotLimits();
    ImVec2 p = ImPlot::PlotToPixels(std::min(a, b), lim.Y.Max), q = ImPlot::PlotToPixels(std::max(a, b), lim.Y.Min);
    if (q.x - p.x < 1.0f) q.x = p.x + 1.0f;
    ImPlot::PushPlotClipRect();
    ImDrawList* dl = ImPlot::GetPlotDrawList();
    if (fill) dl->AddRectFilled(p, q, kSelFill);
    dl->AddRect(p, q, kSelLine, 0.0f, 0, 1.0f);
    ImPlot::PopPlotClipRect();
}

void plot_geometry(View& v) {
    const ImVec2 pp = ImPlot::GetPlotPos(), ps = ImPlot::GetPlotSize();
    const ImPlotRect lim = ImPlot::GetPlotLimits();
    v.report(pp, ps, {lim.X.Min, lim.X.Max, lim.Y.Min, lim.Y.Max});
}

std::string step_detail(const View& v, int64_t step) {
    Detail d;
    d.integer("step", step);
    const int64_t i = step - (int64_t)v.numeric.start();
    if (i >= 0 && (size_t)i < v.numeric.samples().size() && std::isfinite(v.numeric.samples()[(size_t)i])) d.num("value", v.numeric.samples()[(size_t)i]);
    return d.str();
}

// ---- histogram -------------------------------------------------------------
std::string bin_detail(const View& v, int64_t b) {
    const double lo = v.numeric.low(), w = ((double)v.numeric.high() - lo) / (double)std::max<size_t>(1, v.numeric.samples().size());
    return Detail().integer("bin", b).num("lo", lo + (double)b * w).num("hi", lo + (double)(b + 1) * w)
        .num("count", (double)v.numeric.samples()[(size_t)b]).str();
}

}  // namespace

void Plots::clear_plot_buffers() {
    xs.clear();
    ys.clear();
}

void Plots::request_plot_draw() {
    draw_dirty = true;
}

void Plots::set_follow(bool on) {
    follow = on;
}

void Plots::set_log(bool on) {
    log_y = on;
    fit_once = true;   // Fit the new scale once, as the browser does.
}

void Plots::change_follow(const EventSink& sink, const std::string& name, bool on) {
    if (follow == on) return;
    set_follow(on);
    emit(sink, name, "toggle", Detail().text("name", "follow").flag("on", on).str());
}

void Plots::toggle_follow(const EventSink& sink, const std::string& name) {
    change_follow(sink, name, !follow);
    if (follow) fit_once = true;
}

void Plots::toggle_log(const EventSink& sink, const std::string& name) {
    set_log(!log_y);
    emit(sink, name, "toggle", Detail().text("name", "log").flag("on", log_y).str());
}

void Plots::reset_plot(const EventSink& sink, const std::string& name) {
    change_follow(sink, name, true);
    if (log_y) {
        log_y = false;
        emit(sink, name, "toggle", Detail().text("name", "log").flag("on", false).str());
    }
    fit_once = true;
    pan_pending = false;
    zoom_limits = false;
    if (sel_s1 != sel_s0) emit(sink, name, "select", "{}");
    sel_s0 = sel_s1 = 0;
    request_plot_draw();
}

// ---- series ----------------------------------------------------------------
// Min/max envelope of the series into ~2*buckets points (index order), so a
// long ring draws in bounded time and keeps its spikes.
void Plots::decimate_series(View& v, size_t buckets) {
    v.clear_plot_buffers();
    const size_t n = v.numeric.samples().size();
    const size_t per = (n + buckets - 1) / buckets;
    for (size_t b0 = 0; b0 < n; b0 += per) {
        const size_t b1 = std::min(n, b0 + per);
        size_t imin = b0, imax = b0;
        for (size_t i = b0; i < b1; ++i) {
            if (v.numeric.samples()[i] < v.numeric.samples()[imin]) imin = i;
            if (v.numeric.samples()[i] > v.numeric.samples()[imax]) imax = i;
        }
        const size_t a = std::min(imin, imax), b = std::max(imin, imax);
        v.xs.push_back((double)(v.numeric.start() + a));
        v.ys.push_back(v.numeric.samples()[a]);
        if (b != a) {
            v.xs.push_back((double)(v.numeric.start() + b));
            v.ys.push_back(v.numeric.samples()[b]);
        }
    }
}

// Before BeginPlot: stop following on a pan or a wheel over last frame's
// plot, so that the pan or zoom shows this frame; fit once if asked. The
// wheel zooms about the pointer by the browser element's factor (ImPlot's own
// wheel zoom, a fixed step per event, is off meanwhile).
void Plots::before_plot(CaliperLiveViewsState* S, View& v) {
    const Gesture& g = v.gesture.state();
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 m = io.MousePos;
    const float* a = v.geo_area;
    const bool over = v.geo_valid && m.x >= a[0] && m.y >= a[1] && m.x < a[0] + a[2] && m.y < a[1] + a[3];
    if (v.follow && ((g.down && !g.selecting && g.moved) || (over && io.MouseWheel != 0.0f)))
        v.change_follow(S->events, v.name, false);
    v.zoom_limits = false;
    if (v.pan_pending && a[2] > 0.0f && a[3] > 0.0f) {
        // The drag that stopped following moved the pointer while the axes
        // still fitted the data: pan by all of it now.
        const double* w = v.geo_window;
        const double dx = v.pan_dx / a[2] * (w[1] - w[0]);
        auto ty = [&](double y) { return v.log_y ? std::log10(std::max(y, 1e-300)) : y; };
        auto uy = [&](double t) { return v.log_y ? std::pow(10.0, t) : t; };
        const double y0 = ty(w[2]), y1 = ty(w[3]), dy = v.pan_dy / a[3] * (y1 - y0);
        v.zoom_lim[0] = w[0] - dx;
        v.zoom_lim[1] = w[1] - dx;
        v.zoom_lim[2] = uy(y0 + dy);
        v.zoom_lim[3] = uy(y1 + dy);
        v.zoom_limits = true;
    }
    v.pan_pending = false;
    if (over && io.MouseWheel != 0.0f && a[2] > 0.0f && a[3] > 0.0f) {
        const double f = std::exp(0.15 * (double)io.MouseWheel);
        const double* w = v.geo_window;
        const double cx = w[0] + (m.x - a[0]) / a[2] * (w[1] - w[0]);
        auto ty = [&](double y) { return v.log_y ? std::log10(std::max(y, 1e-300)) : y; };
        auto uy = [&](double t) { return v.log_y ? std::pow(10.0, t) : t; };
        const double y0 = ty(w[2]), y1 = ty(w[3]);
        const double cy = y1 - (m.y - a[1]) / a[3] * (y1 - y0);
        v.zoom_lim[0] = cx + (w[0] - cx) / f;
        v.zoom_lim[1] = cx + (w[1] - cx) / f;
        v.zoom_lim[2] = uy(cy + (y0 - cy) / f);
        v.zoom_lim[3] = uy(cy + (y1 - cy) / f);
        v.zoom_limits = true;
    }
    v.zoom_rate_saved = ImPlot::GetInputMap().ZoomRate;
    ImPlot::GetInputMap().ZoomRate = 0.0f;
    // A log y axis is fitted here, to the positive values only (ImPlot's fit
    // would reach down to a zero value); x is ImPlot's.
    v.log_fit_now = v.log_y && (v.follow || v.fit_once);
    if (v.fit_once) {
        if (v.log_y) ImPlot::SetNextAxisToFit(ImAxis_X1);
        else ImPlot::SetNextAxesToFit();
        v.fit_once = false;
    }
}

// After SetupAxes: this frame's wheel zoom, or the fit of a log y axis to
// the positive values with 5% of their decades as padding (the browser views').
void Plots::setup_zoom(const View& v) {
    if (v.zoom_limits) {
        ImPlot::SetupAxesLimits(v.zoom_lim[0], v.zoom_lim[1], v.zoom_lim[2], v.zoom_lim[3], ImPlotCond_Always);
    } else if (v.log_fit_now) {
        double lo = INFINITY, hi = -INFINITY;
        for (float x : v.numeric.samples())
            if (std::isfinite(x) && x > 0.0f) { lo = std::min(lo, (double)x); hi = std::max(hi, (double)x); }
        if (!(hi >= lo)) { lo = 0.1; hi = 10.0; }
        const double l = std::log10(lo), h = std::log10(hi), pad = std::max(0.05, (h - l) * 0.05);
        ImPlot::SetupAxisLimits(ImAxis_Y1, std::pow(10.0, l - pad), std::pow(10.0, h + pad), ImPlotCond_Always);
    }
}

// Inside the plot, after its items: a double click follows again.
void Plots::after_plot(CaliperLiveViewsState* S, View& v) {
    if (ImPlot::IsPlotHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) v.change_follow(S->events, v.name, true);
}

// After the plot, drawn or not: ImPlot's own wheel zoom back as it was.
void Plots::end_plot_input() {
    ImPlot::GetInputMap().ZoomRate = zoom_rate_saved;
}

// The gesture of a plot (series, histogram) while the host listens for
// events: a left press inside the plot starts it, the drag follows the mouse
// in plot x, the release ends it. ImPlot keeps its own pan, zoom and fit; the
// axes are locked while a selection is dragged so they stay put.
bool Plots::plot_gesture(CaliperLiveViewsState* S, View& v, double mx) {
    if (!v.gesture.track_plot(mx)) return false;
    const Gesture& g = v.gesture.state();
    if (v.follow && !g.selecting && g.moved) {
        // A pan stops following. ImPlot pans from the next frame on; the
        // movement so far is applied then (pan_pending).
        v.change_follow(S->events, v.name, false);
        v.pan_pending = true;
        const ImGuiIO& io = ImGui::GetIO();
        v.pan_dx = io.MousePos.x - g.x0;
        v.pan_dy = io.MousePos.y - g.y0;
    }
    return v.gesture.release_plot();
}

void Plots::draw_series(CaliperCore* core, CaliperLiveViewsState* S, View& v) {
    const bool open = begin_window(core, v, ImVec2(360.0f, 200.0f));
    if (!open) { ImGui::End(); return; }
    const size_t n = v.numeric.samples().size();
    draw_header(core, S, v, kToolPause | kToolLog | kToolFollow);
    under_header(core, S, v);
    {
        char tel[160], line[260];
        telemetry(tel, sizeof tel, S, v);
        if (n)
            std::snprintf(line, sizeof line, "series n=%zu  latest %.6g @ step %llu  %s", n, v.numeric.samples().back(),
                          (unsigned long long)(v.numeric.start() + n - 1), tel);
        else
            std::snprintf(line, sizeof line, "series (no values yet)  %s", tel);
        debug_line(core, line);
    }
    const bool ev = true;   // gestures everywhere; events only through a sink
    const Gesture& g = v.gesture.state();
    before_plot(S, v);
    ImPlotAxisFlags xf, yf;
    plot_flags(S, v, &xf, &yf);
    const bool page_ticks = push_page_ticks(core, S);
    if (ImPlot::BeginPlot("##caliper.series", ImVec2(-1, -1), ImPlotFlags_NoLegend)) {
        ImPlot::SetupAxes("step", nullptr, xf, yf);
        if (v.log_y) ImPlot::SetupAxisScale(ImAxis_Y1, ImPlotScale_Log10);
        setup_zoom(v);
        // The retained steps [lo, hi), as the browser view bounds a selection.
        const int64_t lo = (int64_t)v.numeric.start(), hi = (int64_t)(v.numeric.start() + n);
        if (n) {
            ImPlotSpec line;
            if (S->look.plot) line.LineColor = ImGui::ColorConvertU32ToFloat4(S->look.plot);
            if (n <= kSeriesRawMax) {
                ImPlot::PlotLine("##line", v.numeric.samples().data(), (int)n, 1.0, (double)v.numeric.start(), line);
            } else {
                if (v.draw_dirty) decimate_series(v, 2048);
                ImPlot::PlotLine("##line", v.xs.data(), v.ys.data(), (int)v.xs.size(), line);
            }
            v.draw_dirty = false;
            if (ImPlot::IsPlotHovered() && !(ev && g.down)) {
                const ImPlotPoint mp = ImPlot::GetPlotMousePos();
                const double rel = std::round(mp.x - (double)v.numeric.start());
                const size_t i = (size_t)std::clamp(rel, 0.0, (double)(n - 1));
                const double x = (double)(v.numeric.start() + i), y = v.numeric.samples()[i];
                ImPlotSpec spec;
                spec.Marker = ImPlotMarker_Circle;
                spec.MarkerSize = 4.0f;
                ImPlot::PlotScatter("##hover", &x, &y, 1, spec);
                ImGui::SetTooltip("step %llu\nvalue %.6g", (unsigned long long)(v.numeric.start() + i),
                                  (double)v.numeric.samples()[i]);
                v.panel_events.set_hover_item((int64_t)(v.numeric.start() + i));
                if (ev) {
                    const int64_t step = (int64_t)(v.numeric.start() + i);
                    v.panel_events.emit_hover(S->events, v.name, step, [&] { return step_detail(v, step); });
                }
            } else {
                v.panel_events.set_hover_item(-1);
                if (ev && !g.down) v.panel_events.leave();
            }
        }
        if (ev) {
            const double mx = ImPlot::GetPlotMousePos().x;
            if (plot_gesture(S, v, mx)) {
                const bool had = v.sel_s1 > v.sel_s0;
                if (g.selecting && g.moved) {
                    const int64_t s0 = std::max(lo, (int64_t)std::ceil(std::min(g.d0x, g.d1x)));
                    const int64_t s1 = std::min(hi, (int64_t)std::floor(std::max(g.d0x, g.d1x)) + 1);
                    if (s1 > s0) {
                        v.sel_s0 = s0;
                        v.sel_s1 = s1;
                        emit(S->events, v.name, "select", Detail().ipair("steps", s0, s1).str());
                    } else if (had) {
                        v.sel_s0 = v.sel_s1 = 0;
                        emit(S->events, v.name, "select", "{}");
                    }
                } else if (!g.moved) {
                    if (g.selecting && had) {
                        v.sel_s0 = v.sel_s1 = 0;
                        emit(S->events, v.name, "select", "{}");
                    }
                    if (hi > lo) {
                        const int64_t step = std::clamp((int64_t)std::llround(mx), lo, hi - 1);
                        emit(S->events, v.name, "pick", step_detail(v, step));
                    }
                }
                v.gesture.end_selection();
            }
            if (v.sel_s1 > v.sel_s0) plot_band((double)v.sel_s0, (double)(v.sel_s1 - 1), true);
            if (g.down && g.selecting && g.moved) plot_band(g.d0x, g.d1x, false);
            // A linked selection: markers at the selected steps that are held
            // (at most 4096, the first ones).
            if (v.link.axis() == 4 && n) {
                std::vector<double> mx, my;
                for (int64_t step : v.link.items()) {
                    if (step < lo || step >= hi) continue;
                    const float y = v.numeric.samples()[(size_t)(step - lo)];
                    if (!std::isfinite(y)) continue;
                    mx.push_back((double)step);
                    my.push_back(y);
                    if (mx.size() >= 4096) break;
                }
                if (!mx.empty()) {
                    ImPlotSpec spec;
                    spec.Marker = ImPlotMarker_Circle;
                    spec.MarkerSize = 3.5f;
                    spec.MarkerFillColor = ImGui::ColorConvertU32ToFloat4(kSelLine);
                    spec.MarkerLineColor = ImGui::ColorConvertU32ToFloat4(kSelLine);
                    ImPlot::PlotScatter("##linked", mx.data(), my.data(), (int)mx.size(), spec);
                }
            }
        }
        after_plot(S, v);
        plot_geometry(v);
        ImPlot::EndPlot();
    }
    if (page_ticks) ImGui::PopFont();
    v.end_plot_input();
    ImGui::End();
}

void Plots::draw_histogram(CaliperCore* core, CaliperLiveViewsState* S, View& v) {
    const bool open = begin_window(core, v, ImVec2(360.0f, 200.0f));
    if (!open) { ImGui::End(); return; }
    const size_t B = v.numeric.samples().size();
    draw_header(core, S, v, kToolPause | kToolLog);
    under_header(core, S, v);
    {
        char tel[160], line[220];
        telemetry(tel, sizeof tel, S, v);
        std::snprintf(line, sizeof line, "histogram bins=%zu [%.4g, %.4g]  %s", B, v.numeric.low(), v.numeric.high(), tel);
        debug_line(core, line);
    }
    const bool ev = true;   // gestures everywhere; events only through a sink
    const Gesture& g = v.gesture.state();
    before_plot(S, v);
    ImPlotAxisFlags xf, yf;
    plot_flags(S, v, &xf, &yf);
    const bool page_ticks = push_page_ticks(core, S);
    if (ImPlot::BeginPlot("##caliper.histogram", ImVec2(-1, -1), ImPlotFlags_NoLegend)) {
        ImPlot::SetupAxes(nullptr, "count", xf, yf);
        if (v.log_y) ImPlot::SetupAxisScale(ImAxis_Y1, ImPlotScale_Log10);
        setup_zoom(v);
        const double w = B ? ((double)v.numeric.high() - (double)v.numeric.low()) / (double)B : 1.0;
        if (B) {
            if (v.draw_dirty || v.xs.size() != B) {
                v.xs.resize(B);
                v.ys.resize(B);
                for (size_t i = 0; i < B; ++i) {
                    v.xs[i] = (double)v.numeric.low() + ((double)i + 0.5) * w;
                    v.ys[i] = v.numeric.samples()[i];
                }
                v.draw_dirty = false;
            }
            ImPlotSpec bars;
            if (S->look.plot) bars.FillColor = bars.LineColor = ImGui::ColorConvertU32ToFloat4(S->look.plot);
            ImPlot::PlotBars("##bars", v.xs.data(), v.ys.data(), (int)B, w, bars);
            bool over = false;
            if (ImPlot::IsPlotHovered() && !(ev && g.down)) {
                const ImPlotPoint mp = ImPlot::GetPlotMousePos();
                const double fi = std::floor((mp.x - (double)v.numeric.low()) / w);
                if (fi >= 0.0 && fi < (double)B) {
                    const size_t i = (size_t)fi;
                    over = true;
                    v.panel_events.set_hover_item((int64_t)i);
                    ImGui::SetTooltip("[%.6g, %.6g)\ncount %.6g", (double)v.numeric.low() + (double)i * w,
                                      (double)v.numeric.low() + (double)(i + 1) * w, (double)v.numeric.samples()[i]);
                    if (ev)
                        v.panel_events.emit_hover(S->events, v.name, (int64_t)i,
                                                  [&] { return bin_detail(v, (int64_t)i); });
                }
            }
            if (!over) v.panel_events.set_hover_item(-1);
            if (ev && !over && !g.down) v.panel_events.leave();
        }
        if (ev && B) {
            const double mx = ImPlot::GetPlotMousePos().x;
            if (plot_gesture(S, v, mx)) {
                const bool had = v.sel_s1 > v.sel_s0;
                if (g.selecting && g.moved) {
                    const int64_t b0 = std::max<int64_t>(0, (int64_t)std::floor((std::min(g.d0x, g.d1x) - v.numeric.low()) / w));
                    const int64_t b1 = std::min<int64_t>((int64_t)B, (int64_t)std::ceil((std::max(g.d0x, g.d1x) - v.numeric.low()) / w));
                    if (b1 > b0) {
                        v.sel_s0 = b0;
                        v.sel_s1 = b1;
                        emit(S->events, v.name, "select",
                             Detail().pair("range", v.numeric.low() + (double)b0 * w, v.numeric.low() + (double)b1 * w).str());
                    } else if (had) {
                        v.sel_s0 = v.sel_s1 = 0;
                        emit(S->events, v.name, "select", "{}");
                    }
                } else if (!g.moved) {
                    if (g.selecting && had) {
                        v.sel_s0 = v.sel_s1 = 0;
                        emit(S->events, v.name, "select", "{}");
                    }
                    const double fi = std::floor((mx - (double)v.numeric.low()) / w);
                    if (fi >= 0.0 && fi < (double)B) emit(S->events, v.name, "pick", bin_detail(v, (int64_t)fi));
                }
                v.gesture.end_selection();
            }
            if (v.sel_s1 > v.sel_s0) {
                if (v.sel_s1 > (int64_t)B) v.sel_s0 = v.sel_s1 = 0;   // fewer bins now
                else plot_band(v.numeric.low() + (double)v.sel_s0 * w, v.numeric.low() + (double)v.sel_s1 * w, true);
            }
            if (g.down && g.selecting && g.moved) plot_band(g.d0x, g.d1x, false);
        }
        after_plot(S, v);
        plot_geometry(v);
        ImPlot::EndPlot();
    }
    if (page_ticks) ImGui::PopFont();
    v.end_plot_input();
    ImGui::End();
}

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
