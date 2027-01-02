// The scene panel draws the scene target and sends picks and selections to the host.
#include "runtime/live/live_scene_panel.h"

#include "runtime/embed/embed_core.h"
#include "runtime/embed/render_stats.h"
#include "runtime/interface_engine/ui_panel_surface.h"
#include "runtime/live/live_panel_chrome.h"
#include "runtime/live/live_panel_events.h"
#include "runtime/live/live_panel_gesture.h"
#include "runtime/live/live_panel_store.h"
#include "runtime/live/live_scene.h"
#include "runtime/live/live_views_scene.h"
#include "runtime/live/scene_overlays.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>
#include <vector>

namespace caliper_live_views {

namespace {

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

void ScenePanel::click(bool pending) {
    click_ = pending;
}

bool ScenePanel::begin_hover(ImVec2 pointer, double time_ms) {
    if (click_ || (pointer.x == pointer_.x && pointer.y == pointer_.y)) return false;
    if (!(time_ms - hover_ms_ >= kHoverMs)) return false;
    pointer_ = pointer;
    hover_ms_ = time_ms;
    return true;
}

bool ScenePanel::finish_pick() {
    return std::exchange(click_, false);
}

void ScenePanel::set_hover(std::string text) {
    hover_ = std::move(text);
}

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
        std::snprintf(line, sizeof line, "scene %s  submit %.3f ms  %s", tel, sc->cost().submit_ms,
                      sc->camera_text().c_str());
        debug_line(core, line);
    }
    if (!sc) {
        v.scene_panel.label_positions().clear();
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

    // ---- GPU: compile and submit when something changed (S->paused freezes the view: the
    // source holds its messages, so nothing changes but the camera)
    const uint32_t clear = ImGui::GetColorU32(ImGuiCol_WindowBg) | 0xff000000u;
    std::string why;
    const uint64_t uploaded = sc->counts().bytes_total;
    sc->set_entity_filter("", nullptr);   // the app's window draws every entity; a panel filters its own draws
    if (!sc->render((uint32_t)want_w, (uint32_t)want_h, core->scale, clear, &why)) sc->note(why);
    if (const uint64_t copied = sc->counts().bytes_total - uploaded)   // the class table's texture
        caliper_stats::note_copy(core, v.name, copied);
    v.set_target_size((int)sc->width(), (int)sc->height());
    v.set_target_count(sc->target_creates());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 end(p0.x + avail.x, p0.y + avail.y);
    if (sc->waiting_for_frame()) {
        caliper_ui::draw_scene_wait(dl, p0, end, {}, sc->compiling());
        ImGui::End();
        return;
    }
    draw_scene_image(*sc, *dl, p0, end);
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
                v.scene_panel.click(sc->request_pick(t.x, t.y, &why));
            }
        }
        v.gesture.clear_lasso();
        v.gesture.end_selection();
    }
    // A hover asks for a pick when the pointer moved over the picture, at most 30 times a second,
    // unless a click's pick is in flight; a still pointer asks nothing.
    const double t_ms = hover_time_ms();
    if (hovered && valid && !g.down && v.scene_panel.begin_hover(io.MousePos, t_ms)) {
        const ImVec2 t = target_px(io.MousePos.x, io.MousePos.y);
        std::string why;
        sc->request_pick(t.x, t.y, &why);
    }
    if (!hovered && !v.scene_panel.hover().empty()) v.scene_panel.set_hover({});
    caliper_scene::Hit hit;
    const caliper_scene::PickResult pr = sc->poll_pick(&hit);
    if (pr == caliper_scene::PickResult::Hit || pr == caliper_scene::PickResult::Miss ||
        pr == caliper_scene::PickResult::Dropped) {
        const bool click = v.scene_panel.finish_pick();
        const std::string detail = pr == caliper_scene::PickResult::Hit ? sc->pick_detail(hit) : std::string();
        if (click) {
            if (!detail.empty()) emit(S->events, v.name, "pick", detail);
        } else if (pr != caliper_scene::PickResult::Dropped) {
            const int64_t key = detail.empty() ? -1
                                               : (int64_t(hit.entity.index) << 40) ^ (int64_t(hit.primitive) << 36) ^
                                                     (int64_t(hit.part) << 33) ^ int64_t(hit.item);
            v.panel_events.set_hover_item(detail.empty() ? -1 : int64_t(hit.item));
            v.scene_panel.set_hover(detail.empty() ? std::string()
                                                   : sc->tree().path(hit.entity) + "  " +
                                                         caliper_scene::primitive_name(hit.primitive) + " " +
                                                         std::to_string(hit.item));
            v.panel_events.emit_hover(S->events, v.name, key, [&] { return detail; });
        }
    }
    if (hovered && !v.scene_panel.hover().empty() && !g.down)
        ImGui::SetTooltip("%s", v.scene_panel.hover().c_str());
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
        in.positions = &v.scene_panel.label_positions();
        in.ink = ImGui::GetColorU32(ImGuiCol_Text);
        in.shade = sternbild::col::shade(160);
        in.keep_clear = &keep_clear;
        dl->PushClipRect(p0, ImVec2(p0.x + avail.x, p0.y + avail.y), true);
        caliper_live_views::draw_scene_overlays(in);
        dl->PopClipRect();
    } else v.scene_panel.label_positions().clear();

    v.report_scene(p0, avail, sc->camera_text() + bar_text);
    ImGui::End();
}

}  // namespace caliper_live_views
