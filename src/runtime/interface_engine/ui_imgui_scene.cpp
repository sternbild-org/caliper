// Draw the viewport below its overlay and merge the channels on finish or abort.
#include "runtime/interface_engine/ui_imgui_scene.h"

#include "runtime/interface_engine/ui_draw_surface.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/ui/sternbild_theme.h"
#include "runtime/ui/ui_recovery.h"

#include <algorithm>
#include <cstdint>
#include <utility>

namespace caliper_ui {

void ImGuiScene::delegate(ImRect bounds, ImVec2 size, ImRect panel) {
    thread_.check();
    const ImVec2 rmin = bounds.Min;
    const ImVec2 rmax = bounds.Max;
    scene_rect_min_ = rmin;
    scene_rect_ = UiCanvasRect{rmin.x, rmin.y, size.x, size.y};
    scene_clip_min_ = ImVec2(std::max(rmin.x, panel.Min.x), std::max(rmin.y, panel.Min.y));
    scene_clip_max_ = ImVec2(std::min(rmax.x, panel.Max.x), std::min(rmax.y, panel.Max.y));
    scene_draw_list_ = nullptr;
    scene_splitter_active_ = false;
    scene_delegated_ = true;
    scene_open_ = true;
    last_scene_input_ = UiSceneInput{};
}

bool ImGuiScene::begin(
    ImRect bounds, ImRect panel, const UiSceneOpts& opts, const UiCanvasInput& input,
    UiSceneProvider* provider, std::string_view panel_id, std::string_view id, const UiLookColors& look) {
    thread_.check();
    const ImVec2 rmin = bounds.Min;
    const ImVec2 rmax = bounds.Max;
    scene_rect_min_ = rmin;
    scene_rect_ = UiCanvasRect{rmin.x, rmin.y, std::max(1.0f, rmax.x - rmin.x), std::max(1.0f, rmax.y - rmin.y)};
    scene_clip_min_ = ImVec2(std::max(rmin.x, panel.Min.x), std::max(rmin.y, panel.Min.y));
    scene_clip_max_ = ImVec2(std::min(rmax.x, panel.Max.x), std::min(rmax.y, panel.Max.y));

    fallback_center_x_ = opts.center_x.value_or(0.0);
    fallback_center_y_ = opts.center_y.value_or(0.0);
    fallback_half_height_ = (opts.half_height.has_value() && *opts.half_height > 0.0)
        ? *opts.half_height
        : 1.25;
    fallback_y_down_ = opts.y_down.value_or(false);

    const bool suppress_left_drag = next_scene_suppress_left_drag_;
    next_scene_suppress_left_drag_ = false;
    if (provider) {
        provider->set_next_suppress_left_drag(suppress_left_drag);
        UiSceneProvider::BeginResult res =
            provider->begin_viewport(panel_id, id, rmin, rmax, opts, input, look);
        if (!res.ok)
            return false;
        last_scene_input_ = std::move(res.input);
    } else {
        last_scene_input_ = UiSceneInput{};
        last_scene_input_.canvas = input;
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    scene_draw_list_ = dl;
    scene_splitter_active_ = false;
    if (dl) {
        dl->PushClipRect(scene_clip_min_, scene_clip_max_, true);
        scene_splitter_.Split(dl, 2);
        scene_splitter_.SetCurrentChannel(dl, 1);
        scene_splitter_active_ = true;
    }
    scene_open_ = true;
    return true;
}

void ImGuiScene::stage_points(UiSceneProvider* provider, std::string_view id, const UiScenePoints& pts) {
    thread_.check();
    if (!scene_open_ || !provider)
        return;
    // The scene host copies these arrays into its batch for the frame.
    scene_staged_bytes_ += pts.count * (3 * sizeof(float) + (pts.colors ? sizeof(std::uint32_t) : 0) +
                                        (pts.radii ? sizeof(float) : 0)) +
                           pts.keys.size() * sizeof(UiPickKey);
    provider->stage_points(id, pts);
}

void ImGuiScene::stage_lines(UiSceneProvider* provider, std::string_view id, const UiSceneLines& lines) {
    thread_.check();
    if (!scene_open_ || !provider)
        return;
    scene_staged_bytes_ += lines.count * (3 * sizeof(float) + (lines.colors ? sizeof(std::uint32_t) : 0)) +
                           lines.keys.size() * sizeof(UiPickKey);
    provider->stage_lines(id, lines);
}

std::pair<float, float> ImGuiScene::world_to_pixels(double x, double y) const {
    thread_.check();
    const double w = std::max(1.0, static_cast<double>(scene_rect_.w));
    const double h = std::max(1.0, static_cast<double>(scene_rect_.h));
    const double aspect = w / h;
    const double half_h = std::max(1e-9, fallback_half_height_);
    const double half_w = half_h * aspect;
    const double nx = (x - fallback_center_x_) / half_w;
    const double ny = (fallback_y_down_ ? (fallback_center_y_ - y) : (y - fallback_center_y_)) / half_h;
    const float px = static_cast<float>((nx + 1.0) * 0.5 * w);
    const float py = static_cast<float>((1.0 - ny) * 0.5 * h);
    return {px, py};
}

std::tuple<double, double, double> ImGuiScene::pixels_to_world(float px, float py, double z) const {
    thread_.check();
    const double w = std::max(1.0, static_cast<double>(scene_rect_.w));
    const double h = std::max(1.0, static_cast<double>(scene_rect_.h));
    const double aspect = w / h;
    const double half_h = std::max(1e-9, fallback_half_height_);
    const double half_w = half_h * aspect;
    const double nx = (static_cast<double>(px) / w) * 2.0 - 1.0;
    const double ny = 1.0 - (static_cast<double>(py) / h) * 2.0;
    const double wx = fallback_center_x_ + nx * half_w;
    const double wy = fallback_y_down_
        ? (fallback_center_y_ - ny * half_h)
        : (fallback_center_y_ + ny * half_h);
    return {wx, wy, z};
}

bool ImGuiScene::finish(UiSceneProvider* provider, const UiLookColors& look) {
    thread_.check();
    scene_open_ = false;
    if (scene_delegated_) {
        scene_delegated_ = false;
        return false;
    }
    caliper_host::UiCheckpoint::set_active_scene(false);

    ImDrawList* dl = scene_draw_list_;
    scene_draw_list_ = nullptr;
    if (dl && scene_splitter_active_) {
        scene_splitter_.SetCurrentChannel(dl, 0);
        if (provider) {
            last_scene_input_ = provider->finish_viewport(dl);
            if (last_scene_input_.waiting) {
                // Hide the overlays until the first scene draw.
                scene_splitter_._Channels[1]._CmdBuffer.clear();
                scene_splitter_._Channels[1]._IdxBuffer.clear();
            }
        } else {
            const ImVec2 p0(scene_rect_.x, scene_rect_.y);
            const ImVec2 p1(scene_rect_.x + scene_rect_.w, scene_rect_.y + scene_rect_.h);
            const ImU32 deep = look.deep ? look.deep : sternbild::col::deep;
            const ImU32 rule = look.rule_faint ? look.rule_faint : sternbild::col::rule_faint;
            dl->AddRectFilled(p0, p1, deep);
            // Dear ImGui 1.92.8+ AddRect signature: (p_min, p_max, col, rounding, thickness, flags).
            dl->AddRect(p0, p1, rule, 0.0f, 1.0f, ImDrawFlags_None);
        }
        scene_splitter_.Merge(dl);
        scene_splitter_active_ = false;
        dl->PopClipRect();
        UiDrawSurface::restore_window_clip_rect();
    } else if (provider) {
        last_scene_input_ = provider->finish_viewport(nullptr);
    }
    return true;
}

void ImGuiScene::abort(UiSceneProvider* provider) {
    thread_.check();
    scene_open_ = false;
    if (scene_delegated_) {
        scene_delegated_ = false;
        return;
    }
    caliper_host::UiCheckpoint::set_active_scene(false);

    ImDrawList* dl = scene_draw_list_;
    scene_draw_list_ = nullptr;
    if (dl && scene_splitter_active_) {
        scene_splitter_.Merge(dl);
        scene_splitter_active_ = false;
        dl->PopClipRect();
        UiDrawSurface::restore_window_clip_rect();
    }
    if (provider)
        provider->abort_viewport();
}

}  // namespace caliper_ui
