#include "protocol/base/load_log.h"
#include "runtime/live/ui_scene_host.h"
#include "runtime/live/staged_marks.h"

#include "caliper/live_net.h"
#include "gpu/colormaps/colormap_keys.h"
#include "gpu/colormaps/colormap_tables.h"
#include "compute/gfx/gfx.h"
#include "gpu/shaders/generated/programs.h"
#include "runtime/live/camera_drag.h"
#include "runtime/live/camera_input.h"
#include "runtime/live/live_scene.h"
#include "runtime/live/live_views_scene.h"
#include "runtime/live/scene_digest.h"
#include "runtime/live/scene_source_columns.h"
#include "runtime/live/viewport_key_masks.h"
#include "runtime/live/viewport_overlays.h"
#include "runtime/live/viewport_projection.h"
#include "protocol/net/wire.h"
#include "runtime/scene/camera.h"
#include "runtime/scene/pick.h"
#include "runtime/scene/scene_palette.h"
#include "runtime/ui/sternbild_theme.h"
#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_render_owner.h"

#if defined(CALIPER_HAVE_DRAW)
#include "runtime/draw/draw_host.h"
#include "runtime/draw/draw_runtime.h"
#include "runtime/draw/key_mask.h"
#endif

#include <imgui.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace caliper_live_views {
namespace {

constexpr int kMaxViewportTargetPx = 8192;
constexpr int kViewportResizeHysteresisPx = 8;
constexpr int kViewportIdleEvictFrames = 2;
constexpr std::size_t kMaxCachedViewports = 32;
constexpr int kSourceTextureIdleEvictFrames = 120;
// Preserve the original widget cache bound for source bytes without history ownership.
constexpr std::size_t kMaxTransientSourceTextures = 32;
// The existing 32 widget slots each retain the default 64 source-history steps.
constexpr std::size_t kMaxCachedSourceTextures = 2048;
// Source texture residency uses the existing 64 MiB UI memory guard.
constexpr std::size_t kSourceTextureCacheBytes = 67108864;

std::uint8_t to_u8_channel(double v, bool is_float_dtype) {
    if (!std::isfinite(v))
        return 0u;
    const double scaled = is_float_dtype ? (v * 255.0) : v;
    return static_cast<std::uint8_t>(std::clamp(std::lround(scaled), 0l, 255l));
}

#if defined(CALIPER_HAVE_DRAW)
class FilteredDrawFeed final : public caliper_draw::DrawFeed {
public:
    void configure(caliper_draw::DrawFeed* base, const std::string& program_filter) {
        if (base_ != base || filter_ != program_filter) {
            base_ = base;
            filter_ = program_filter;
            ++salt_;
        }
    }

    std::uint64_t revision() const override {
        const std::uint64_t r = base_ ? base_->revision() : 0ull;
        return r ^ (salt_ * 0x9e3779b97f4a7c15ull);
    }

    std::vector<caliper_draw::PanelProgram> programs() const override {
        std::vector<caliper_draw::PanelProgram> out;
        if (!base_)
            return out;
        for (caliper_draw::PanelProgram& p : base_->programs()) {
            if (filter_.empty() || p.instance.program == filter_)
                out.push_back(std::move(p));
        }
        return out;
    }

    void frame(caliper_draw::DrawRuntime& runtime, caliper_draw::FrameInputs* in) override {
        if (base_)
            base_->frame(runtime, in);
    }

    void status(const caliper_draw::DrawRuntime& runtime) override {
        if (base_)
            base_->status(runtime);
    }

    caliper_draw::DrawChecks checks() const override {
        return base_ ? base_->checks() : caliper_draw::DrawChecks::pieces();
    }

private:
    caliper_draw::DrawFeed* base_ = nullptr;
    std::string filter_;
    std::uint64_t salt_ = 1;
};
#endif

bool has_explicit_camera_opts(const caliper_ui::UiSceneOpts& opts) {
    return !opts.camera.empty() ||
           opts.y_down.has_value() ||
           opts.center_x.has_value() ||
           opts.center_y.has_value() ||
           opts.half_height.has_value() ||
           opts.target.has_value() ||
           opts.distance.has_value() ||
           opts.azimuth.has_value() ||
           opts.elevation.has_value() ||
           !opts.up.empty();
}

caliper_scene::ViewCamera build_initial_camera(
    const caliper_ui::UiSceneOpts& opts,
    bool want_3d,
    bool has_pan_zoom_program) {
    if (want_3d) {
        caliper_scene::Orbit o;
        o.up = (opts.up == "z") ? caliper_scene::Axis::PosZ : caliper_scene::Axis::PosY;
        if (opts.target.has_value()) {
            o.target[0] = (*opts.target)[0];
            o.target[1] = (*opts.target)[1];
            o.target[2] = (*opts.target)[2];
        }
        o.distance = opts.distance.value_or(3.0);
        if (opts.azimuth.has_value())
            o.azimuth = (*opts.azimuth) * caliper_scene::kPi / 180.0;
        if (opts.elevation.has_value())
            o.elevation = std::clamp(*opts.elevation, -89.0, 89.0) * caliper_scene::kPi / 180.0;
        return o;
    }

    caliper_scene::PanZoom pz;
    pz.y_down = opts.y_down.value_or(false);
    pz.center[0] = opts.center_x.value_or(0.0);
    pz.center[1] = opts.center_y.value_or(0.0);
    if (opts.half_height.has_value())
        pz.half_height = *opts.half_height;
    else
        pz.half_height = has_pan_zoom_program ? 1.0 : 1.25;
    return pz;
}

}  // namespace

// These references are valid only during a call for the open viewport.
struct PickViewport {
    const StagedMarks& marks;
    const ProgramPaths& program_paths;
    const std::string& panel_id;
    ImVec2 rmin, rmax;
    int want_w, want_h;
    bool has_pan_zoom_program;
    bool is_3d;
    bool drag_down;
    bool gesture_captured_this_frame;
};

class ViewportPicks {
public:
    bool adopt_view_serial(std::uint64_t serial);
    bool has_pending_click() const;
    void cancel_pending_hover_pick(SceneView& view);
    void poll_pending_pick(SceneView& view, const PickViewport& viewport);
    bool try_immediate_staged_pick(
        const SceneView& view, const PickViewport& viewport, const caliper_ui::UiCanvasInput& canvas_inp);
    void request_gpu_pick(
        SceneView& view, const PickViewport& viewport, const caliper_ui::UiCanvasInput& canvas_inp);

    const auto& click() const { return frame_click_pick; }
    const auto& hover() const { return hover_pick; }
    void deliver(caliper_ui::UiSceneInput& out, bool used_gpu_pick);

private:
    enum class PickKind { None, Click, Hover };

    void request_pick_at(SceneView& view, PickKind kind, float mx_phys, float my_phys);
    caliper_ui::UiPickData build_entity_pick_data(
        const PickViewport& viewport, const SceneView& view,
        const caliper_scene::Hit& hit, bool* out_selectable) const;

    std::uint64_t view_serial = 0;
    PickKind pending_kind = PickKind::None;
    bool entity_pending = false;
    bool program_pending = false;
    std::uint64_t program_ticket = 0;
    float pick_x_phys = 0.0f;
    float pick_y_phys = 0.0f;
    std::optional<caliper_ui::UiPickData> entity_pick;
    bool entity_selectable = true;
    float entity_depth = 1.0f;
    std::optional<caliper_ui::UiPickData> program_pick;
    float program_depth = 1.0f;
    std::optional<caliper_ui::UiPickData> frame_click_pick;
    std::optional<caliper_ui::UiPickData> hover_pick;
    bool has_hover_attempt = false;
    std::chrono::steady_clock::time_point last_hover_request{};
};

namespace {

constexpr double kHoverPickIntervalMs = 33.0;  // ~30 Hz hover picking

#if defined(CALIPER_HAVE_DRAW)
caliper_ui::UiPickData build_program_pick_data(const caliper_draw::PickedItem& picked) {
    caliper_ui::UiPickData out;
    out.program = picked.program;
    out.item = static_cast<std::int64_t>(picked.item);
    out.step = picked.step;
    for (const auto& kv : picked.fields)
        out.fields[kv.first] = kv.second;
    if (const auto it = out.fields.find("index"); it != out.fields.end() && std::isfinite(it->second))
        out.index = static_cast<std::int64_t>(std::llround(it->second));
    else
        out.index = static_cast<std::int64_t>(picked.item);
    return out;
}
#endif

double point_seg_dist2_2d(double px, double py, double ax, double ay, double bx, double by) {
    const double vx = bx - ax;
    const double vy = by - ay;
    const double l2 = vx * vx + vy * vy;
    if (l2 <= 1e-12) {
        const double dx = px - ax;
        const double dy = py - ay;
        return dx * dx + dy * dy;
    }
    const double t = std::clamp(((px - ax) * vx + (py - ay) * vy) / l2, 0.0, 1.0);
    const double cx = ax + t * vx;
    const double cy = ay + t * vy;
    const double dx = px - cx;
    const double dy = py - cy;
    return dx * dx + dy * dy;
}

}  // namespace

bool ViewportPicks::adopt_view_serial(std::uint64_t serial) {
    if (view_serial == serial)
        return false;
    view_serial = serial;
    pending_kind = PickKind::None;
    entity_pending = false;
    program_pending = false;
    program_ticket = 0;
    entity_pick.reset();
    program_pick.reset();
    frame_click_pick.reset();
    hover_pick.reset();
    return true;
}

bool ViewportPicks::has_pending_click() const {
    return pending_kind == PickKind::Click && (entity_pending || program_pending);
}

caliper_ui::UiPickData ViewportPicks::build_entity_pick_data(
    const PickViewport& viewport,
    const SceneView& view,
    const caliper_scene::Hit& hit,
    bool* out_selectable) const {
    if (out_selectable) *out_selectable = true;
    caliper_ui::UiPickData out;
    const std::string raw_path = view.tree().path(hit.entity);
    const bool is_lines = (hit.primitive == caliper_scene::Primitive::Lines);
    const auto mit = viewport.marks.parts().find(StagedMarkKey{raw_path, is_lines});
    if (mit != viewport.marks.parts().end() && out_selectable) {
        *out_selectable = mit->second.selectable;
    }
    if (mit != viewport.marks.parts().end() && !mit->second.key_space.empty()) {
        out.entity = mit->second.entity;
        out.space = mit->second.key_space;
    } else if (const auto sit = viewport.marks.source_paths().find(raw_path);
               sit != viewport.marks.source_paths().end() && !sit->second.empty()) {
        out.entity = sit->second;
        out.space = sit->second;
    } else if (const auto it = viewport.marks.part_paths().find(raw_path); it != viewport.marks.part_paths().end()) {
        out.entity = it->second;
    } else if (raw_path.rfind("luau/", 0) == 0) {
        out.entity = raw_path.substr(5);
    } else if (!raw_path.empty() && raw_path[0] == '/') {
        out.entity = raw_path.substr(1);
    } else {
        out.entity = blueprint_path(viewport.program_paths, raw_path);
    }
    if (!viewport.panel_id.empty())
        out.panel = viewport.panel_id;

    std::int64_t idx = static_cast<std::int64_t>(hit.item);
    if (hit.primitive == caliper_scene::Primitive::Image &&
        hit.part == caliper_scene::DrawPart::Batch) {
        const caliper_scene::Batch* b = view.tree().batch(hit.entity, caliper_scene::Primitive::Image);
        idx = (hit.has_pixel && b)
            ? static_cast<std::int64_t>(hit.pixel[1]) * b->image_width + hit.pixel[0]
            : 0;
    }
    if (mit != viewport.marks.parts().end() && !mit->second.key_space.empty()) {
        if (mit->second.is_segment_keyed() && idx >= 0) {
            const std::int64_t seg = idx / 2;
            out.index = seg;
            if (static_cast<std::size_t>(seg) < mit->second.keys.size())
                out.key = mit->second.key_for(static_cast<std::size_t>(seg));
            else
                out.key = caliper_ui::UiPickKey::from_int(seg);
        } else {
            out.index = idx;
            if (idx >= 0 && static_cast<std::size_t>(idx) < mit->second.count)
                out.key = mit->second.key_for(static_cast<std::size_t>(idx));
            else
                out.key = caliper_ui::UiPickKey::from_int(idx);
        }
    } else {
        out.index = idx;
        out.key = caliper_ui::UiPickKey::from_int(idx);
    }
    if (out.space.has_value() && !out.space->empty())
        out.row = out.index;
    out.row_id = view.row_id(raw_path, hit.primitive, idx);

    if (hit.has_position) {
        out.x = hit.position.x;
        out.y = hit.position.y;
        out.z = hit.position.z;
    } else if (view.width() > 0 && view.height() > 0) {
        const caliper_scene::PickWindow win = caliper_scene::pick_window(
            pick_x_phys, pick_y_phys, caliper_scene::PickWindow{}.radius, view.width(), view.height());
        const double px_phys = static_cast<double>(win.x0) + static_cast<double>(hit.texel[0]) + 0.5;
        const double py_phys = static_cast<double>(win.y0) + static_cast<double>(hit.texel[1]) + 0.5;
        const float rect_w = std::max(1.0f, viewport.rmax.x - viewport.rmin.x);
        const float rect_h = std::max(1.0f, viewport.rmax.y - viewport.rmin.y);
        const float lx = static_cast<float>(px_phys * rect_w / view.width());
        const float ly = static_cast<float>(py_phys * rect_h / view.height());
        const ViewportProjection projection(view, viewport.has_pan_zoom_program, viewport.rmin,
                                            viewport.rmax, viewport.want_w, viewport.want_h);
        const auto [wx, wy, wz] = projection.pixels_to_world(lx, ly, 0.0);
        out.x = wx;
        out.y = wy;
        out.z = wz;
    }
    return out;
}

void ViewportPicks::request_pick_at(SceneView& view, PickKind kind, float mx_phys, float my_phys) {
    std::string why;
    pending_kind = kind;
    pick_x_phys = mx_phys;
    pick_y_phys = my_phys;
    entity_pick.reset();
    entity_selectable = true;
    program_pick.reset();
    entity_depth = 1.0f;
    program_depth = 1.0f;

    entity_pending = view.request_pick(mx_phys, my_phys, &why);
    program_ticket = view.request_program_pick(mx_phys, my_phys, &why);
    program_pending = (program_ticket != 0);
    if (!entity_pending && !program_pending) {
        if (kind == PickKind::Hover)
            hover_pick.reset();
        pending_kind = PickKind::None;
    }
}

void ViewportPicks::poll_pending_pick(SceneView& view, const PickViewport& viewport) {
    if (pending_kind == PickKind::None)
        return;

    if (entity_pending) {
        caliper_scene::Hit hit;
        const caliper_scene::PickResult pr = view.poll_pick(&hit);
        if (pr != caliper_scene::PickResult::Pending) {
            entity_pending = false;
            if (pr == caliper_scene::PickResult::Hit &&
                hit.part != caliper_scene::DrawPart::Frustum &&
                hit.part != caliper_scene::DrawPart::Axes) {
                bool selectable = true;
                entity_pick = build_entity_pick_data(viewport, view, hit, &selectable);
                entity_selectable = selectable;
                entity_depth = hit.depth;
            }
        }
    }

    if (program_pending) {
#if defined(CALIPER_HAVE_DRAW)
        caliper_draw::PickedItem picked;
        float depth = 1.0f;
        const caliper_scene::PickResult pr = view.poll_program_pick(program_ticket, &picked, &depth);
        if (pr != caliper_scene::PickResult::Pending) {
            program_pending = false;
            program_ticket = 0;
            if (pr == caliper_scene::PickResult::Hit) {
                program_pick = build_program_pick_data(picked);
                program_depth = depth;
            }
        }
#else
        program_pending = false;
        program_ticket = 0;
#endif
    }

    if (entity_pending || program_pending)
        return;

    std::optional<caliper_ui::UiPickData> winner;
    bool winner_selectable = true;
    if (program_pick.has_value() &&
        (!entity_pick.has_value() || !(entity_depth < program_depth))) {
        winner = std::move(program_pick);
        winner_selectable = true;
    } else if (entity_pick.has_value()) {
        winner = std::move(entity_pick);
        winner_selectable = entity_selectable;
    }
    entity_pick.reset();
    entity_selectable = true;
    program_pick.reset();

    const PickKind resolved_kind = pending_kind;
    pending_kind = PickKind::None;

    if (resolved_kind == PickKind::Click) {
        if (winner_selectable)
            frame_click_pick = winner;
        else
            frame_click_pick.reset();
        if (winner.has_value())
            hover_pick = winner;
    } else if (resolved_kind == PickKind::Hover) {
        hover_pick = winner;
    }
}

void ViewportPicks::cancel_pending_hover_pick(SceneView& view) {
    hover_pick.reset();
    if (pending_kind != PickKind::Hover)
        return;
    if (entity_pending) {
        caliper_scene::Hit hit;
        (void)view.poll_pick(&hit);
    }
    if (program_pending) {
#if defined(CALIPER_HAVE_DRAW)
        caliper_draw::PickedItem picked;
        float depth = 1.0f;
        (void)view.poll_program_pick(program_ticket, &picked, &depth);
#endif
    }
    pending_kind = PickKind::None;
    entity_pending = false;
    program_pending = false;
    program_ticket = 0;
    entity_pick.reset();
    entity_selectable = true;
    program_pick.reset();
    entity_depth = 1.0f;
    program_depth = 1.0f;
}

bool ViewportPicks::try_immediate_staged_pick(
    const SceneView& view, const PickViewport& viewport, const caliper_ui::UiCanvasInput& canvas_inp) {
    const ImVec2 p0 = viewport.rmin;
    const ImVec2 p1 = viewport.rmax;
    constexpr std::size_t kImmediatePickCap = 65536;
    if (viewport.gesture_captured_this_frame) {
        hover_pick.reset();
        frame_click_pick.reset();
        return true;
    }
    if (viewport.marks.parts().empty())
        return false;
#if defined(CALIPER_HAVE_DRAW)
    if (!view.draw_runtimes().empty())
        return false;
#endif
    std::size_t total_items = 0;
    bool has_keyed_part = false;
    for (const auto& [pk, part] : viewport.marks.parts()) {
        (void)pk;
        if (part.key_space.empty() || part.count == 0)
            continue;
        has_keyed_part = true;
        total_items += part.count;
        if (total_items > kImmediatePickCap)
            return false;
    }
    if (!has_keyed_part)
        return false;

    if (!canvas_inp.hovered && !canvas_inp.clicked.left) {
        hover_pick.reset();
        return true;
    }
    if (viewport.drag_down && !canvas_inp.clicked.left)
        return true;

    caliper_scene::Mat4 clip;
    if (!compute_viewport_clip(
            view, view.effective_camera(), viewport.has_pan_zoom_program, p0, p1,
            viewport.want_w, viewport.want_h, &clip, nullptr)) {
        return false;
    }
    const double rect_w = std::max(1.0, static_cast<double>(p1.x - p0.x));
    const double rect_h = std::max(1.0, static_cast<double>(p1.y - p0.y));
    const double mx = static_cast<double>(canvas_inp.x);
    const double my = static_cast<double>(canvas_inp.y);

    auto proj = [&](double x, double y, double z, double* lx, double* ly, double* nz) -> bool {
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
            return false;
        double hp[4] = {};
        caliper_scene::transform_h(clip, {x, y, z}, hp);
        if (!std::isfinite(hp[3]) || hp[3] <= 1e-9)
            return false;
        const double nx = hp[0] / hp[3];
        const double ny = hp[1] / hp[3];
        const double ndc_z = hp[2] / hp[3];
        if (!std::isfinite(nx) || !std::isfinite(ny) || !std::isfinite(ndc_z))
            return false;
        *lx = (nx + 1.0) * 0.5 * rect_w;
        *ly = (1.0 - ny) * 0.5 * rect_h;
        *nz = ndc_z;
        return true;
    };

    bool found = false;
    double best_z = std::numeric_limits<double>::infinity();
    double best_d2 = std::numeric_limits<double>::infinity();
    const StagedMarkPart* best_part = nullptr;
    std::size_t best_idx = 0;
    std::array<double, 3> best_pos{0.0, 0.0, 0.0};

    for (const auto& [pk, part] : viewport.marks.parts()) {
        (void)pk;
        if (part.key_space.empty() || part.count == 0)
            continue;
        if (!part.is_lines) {
            const double hr = std::max(8.0, static_cast<double>(part.size_px) * 0.5 + 5.0);
            const double hr2 = hr * hr;
            for (std::size_t i = 0; i < part.count; ++i) {
                const auto pos = part.read_pos(i);
                double lx = 0.0, ly = 0.0, nz = 0.0;
                if (!proj(pos[0], pos[1], pos[2], &lx, &ly, &nz))
                    continue;
                const double dx = lx - mx;
                const double dy = ly - my;
                const double d2 = dx * dx + dy * dy;
                if (d2 <= hr2) {
                    const bool better = !found ||
                        (viewport.is_3d ? (nz < best_z - 1e-4 || (std::fabs(nz - best_z) <= 1e-4 && d2 < best_d2))
                                  : (d2 < best_d2));
                    if (better) {
                        found = true;
                        best_z = nz;
                        best_d2 = d2;
                        best_part = &part;
                        best_idx = i;
                        best_pos = pos;
                    }
                }
            }
        } else {
            const double hr = std::max(6.0, static_cast<double>(part.size_px) * 0.5 + 4.0);
            const double hr2 = hr * hr;
            const std::size_t step = part.strip ? 1u : 2u;
            for (std::size_t i = 0; i + 1 < part.count; i += step) {
                const auto a = part.read_pos(i);
                const auto b = part.read_pos(i + 1);
                double ax = 0.0, ay = 0.0, az = 0.0;
                double bx = 0.0, by = 0.0, bz = 0.0;
                if (!proj(a[0], a[1], a[2], &ax, &ay, &az) || !proj(b[0], b[1], b[2], &bx, &by, &bz))
                    continue;
                const double d2 = point_seg_dist2_2d(mx, my, ax, ay, bx, by);
                if (d2 <= hr2) {
                    const double nz = 0.5 * (az + bz);
                    const bool better = !found ||
                        (viewport.is_3d ? (nz < best_z - 1e-4 || (std::fabs(nz - best_z) <= 1e-4 && d2 < best_d2))
                                  : (d2 < best_d2));
                    if (better) {
                        found = true;
                        best_z = nz;
                        best_d2 = d2;
                        best_part = &part;
                        best_idx = part.is_segment_keyed() ? (i / 2u) : i;
                        best_pos = a;
                    }
                }
            }
        }
    }

    if (found && best_part) {
        caliper_ui::UiPickData pick;
        pick.key = best_part->key_for(best_idx);
        pick.space = best_part->key_space;
        if (!viewport.panel_id.empty())
            pick.panel = viewport.panel_id;
        pick.entity = best_part->entity;
        pick.index = static_cast<std::int64_t>(best_idx);
        pick.row = static_cast<std::int64_t>(best_idx);
        pick.x = best_pos[0];
        pick.y = best_pos[1];
        pick.z = best_pos[2];
        if (canvas_inp.hovered)
            hover_pick = pick;
        if (canvas_inp.clicked.left && best_part->selectable)
            frame_click_pick = std::move(pick);
    } else if (canvas_inp.hovered) {
        hover_pick.reset();
    }
    return true;
}

void ViewportPicks::request_gpu_pick(
    SceneView& view, const PickViewport& viewport, const caliper_ui::UiCanvasInput& canvas_inp) {
    const float rect_w = std::max(1.0f, viewport.rmax.x - viewport.rmin.x);
    const float rect_h = std::max(1.0f, viewport.rmax.y - viewport.rmin.y);
    const float kx = view.width() ? static_cast<float>(view.width()) / rect_w : 1.0f;
    const float ky = view.height() ? static_cast<float>(view.height()) / rect_h : 1.0f;
    const float mx_phys = std::clamp(canvas_inp.x * kx, 0.0f, static_cast<float>(std::max<uint32_t>(view.width(), 1)));
    const float my_phys = std::clamp(canvas_inp.y * ky, 0.0f, static_cast<float>(std::max<uint32_t>(view.height(), 1)));

    if (canvas_inp.clicked.left && view.width() > 0 && view.height() > 0) {
        request_pick_at(view, PickKind::Click, mx_phys, my_phys);
        poll_pending_pick(view, viewport);
    } else if (canvas_inp.hovered && !viewport.drag_down &&
               !canvas_inp.down.left && !canvas_inp.down.right && !canvas_inp.down.middle &&
               pending_kind != PickKind::Click &&
               view.width() > 0 && view.height() > 0) {
        const auto now = std::chrono::steady_clock::now();
        const double elapsed_ms = has_hover_attempt
            ? std::chrono::duration<double, std::milli>(now - last_hover_request).count()
            : kHoverPickIntervalMs;
        if (pending_kind == PickKind::None && elapsed_ms >= kHoverPickIntervalMs) {
            has_hover_attempt = true;
            last_hover_request = now;
            request_pick_at(view, PickKind::Hover, mx_phys, my_phys);
            poll_pending_pick(view, viewport);
        } else if (pending_kind == PickKind::Hover) {
            poll_pending_pick(view, viewport);
        }
    } else if (pending_kind == PickKind::Click) {
        poll_pending_pick(view, viewport);
    }
}

void ViewportPicks::deliver(caliper_ui::UiSceneInput& out, bool used_gpu_pick) {
    out.pick = frame_click_pick;
    out.hover_pick = hover_pick;
    if (out.pick) out.pick->gpu_origin = used_gpu_pick;
    if (out.hover_pick) out.hover_pick->gpu_origin = used_gpu_pick;
    frame_click_pick.reset();
}

struct UiSceneHost::Impl {
    struct ViewportKey {
        std::string panel_id;
        std::string viewport_id;
        bool operator<(const ViewportKey& o) const {
            if (panel_id != o.panel_id) return panel_id < o.panel_id;
            return viewport_id < o.viewport_id;
        }
    };

    struct ViewportEntry {
        std::unique_ptr<SceneView> owned_view;
        bool described = false;
        bool is_3d = false;
        std::string up_applied;
        bool camera_initialized = false;
        caliper_scene::ViewCamera initial_camera = caliper_scene::PanZoom{};

        // Interactive camera drag state.
        bool drag_down = false;
        int drag_button = 0;
        CameraPress<SceneCameraState> press;

        StagedMarks marks;
        ProgramPaths program_paths;          // of the borrowed live scene

#if defined(CALIPER_HAVE_DRAW)
        FilteredDrawFeed filtered_feed;
#endif

        ViewportPicks picks;
        bool gesture_captured_this_frame = false;
        std::optional<caliper_ui::UiRegionGesture> last_region_gesture;
        int last_used_frame = 0;
        std::uint64_t last_used_seq = 0;
    };

    struct ActiveViewport {
        bool open = false;
        std::string panel_id;
        ViewportEntry* entry = nullptr;
        SceneView* view = nullptr;
        bool borrowed = false;
        bool saved_borrowed_state = false;
        bool prev_scale_bar = false;
        caliper_draw::DrawFeed* prev_draw_feed = nullptr;
        caliper_draw::KeyMasks* prev_key_masks = nullptr;
        caliper_draw::DrawFeed* feed = nullptr;
        bool has_pan_zoom_program = false;
        bool has_orbit_program = false;
        ImVec2 rmin{0.0f, 0.0f};
        ImVec2 rmax{0.0f, 0.0f};
        int want_w = 1;
        int want_h = 1;
        caliper_ui::UiSceneOpts opts;
        caliper_ui::UiCanvasInput canvas_input;
        caliper_ui::UiLookColors look;
    };

    caliper_gfx::Backend* gfx = nullptr;
    const caliper_gfx::ProgramDesc* programs = nullptr;
    std::vector<caliper::BoundSource> frame_sources;
    bool panel_gpu_work = false;
    std::size_t source_texture_budget = kSourceTextureCacheBytes;
    bool source_texture_guard = false;
    struct Sources final : SourceSnapshot {
        std::vector<caliper::BoundSource> states;
        std::map<caliper_draw::DrawFeed*, std::shared_ptr<caliper_draw::DrawFeed>> feeds;
        std::set<std::string> panels;
    };
    std::shared_ptr<const Sources> retained_sources;
    std::set<caliper_draw::DrawFeed*> frame_feeds;
    std::set<std::string> frame_panels;
    bool borrowed_entities = false;
    bool piece = false;
    BackendOpener opener;
    float pixel_scale = 1.0f;
    DrawFeedResolver draw_feed_resolver;
    PanelSceneResolver panel_scene_resolver;
    LiveSceneResolver live_scene_resolver;
    BeforeDrawHook before_draw_hook;
    PreRenderWritesHook pre_render_writes_hook;
    PreRenderWritesExHook pre_render_writes_ex_hook;
    struct SourceTextureKey {
        std::string panel_id;
        std::string widget_id;
        std::uint64_t version = 0;
        bool operator<(const SourceTextureKey& o) const {
            if (panel_id != o.panel_id) return panel_id < o.panel_id;
            if (widget_id != o.widget_id) return widget_id < o.widget_id;
            return version < o.version;
        }
    };

    struct SourceTextureEntry {
        std::shared_ptr<const void> cache_lease = std::make_shared<int>(0);
        std::uint64_t data_digest = 0;
        std::uint64_t render_digest = 0;
        int width = 0;
        int height = 0;
        int channels = 0;
        float auto_vmin = 0.0f;
        float auto_vmax = 1.0f;
        caliper_gfx::Buffer values_buf;
        std::size_t values_buf_bytes = 0;
        caliper_gfx::Texture rgba_tex;
        caliper_gfx::BindGroup group0;
        int last_used_frame = 0;
        std::uint64_t last_used_seq = 0;
        std::weak_ptr<const void> source_owner;
        bool retained = false;
        std::string panel;
        std::size_t bytes() const { return (rgba_tex ? std::size_t(width) * height * 4 : 0) + values_buf_bytes; }
    };

    struct DyingSourceTexture {
        std::string panel;
        std::size_t bytes = 0;
        std::shared_ptr<const void> cache_lease;
        int retired_frame = 0;
        caliper_gfx::BindGroup group0;
        caliper_gfx::Texture rgba_tex;
        caliper_gfx::Buffer values_buf;
    };

    std::shared_ptr<const void> viewport_texture_lease;
    ViewportKeyMasks mask_state;

    void refresh_key_colors() {
        for (auto& [key, viewport] : viewports)
            if (viewport->owned_view) viewport->owned_view->refresh_key_colors();
    }

    std::map<ViewportKey, std::unique_ptr<ViewportEntry>> viewports;
    std::map<SourceTextureKey, SourceTextureEntry> source_textures;
    std::vector<DyingSourceTexture> dying_source_textures;
    caliper_gfx::Program cmap_program;
    caliper_gfx::Pipeline cmap_pipeline;
    caliper_gfx::BindGroup cmap_group1;
    caliper_gfx::cmap::KeyBlockCache cmap_keys{64};
    ActiveViewport active;
    bool next_suppress_left_drag = false;
    int fallback_frame = 0;
    std::uint64_t use_seq = 0;

    void release_source_texture_entry(SourceTextureEntry& e) {
        if (gfx) {
            if (e.group0) gfx->release(e.group0);
            if (e.rgba_tex) gfx->release(e.rgba_tex);
            if (e.values_buf) gfx->release(e.values_buf);
        }
        e.group0 = {};
        e.rgba_tex = {};
        e.values_buf = {};
        e.values_buf_bytes = 0;
        e.data_digest = 0;
        e.render_digest = 0;
        e.width = 0;
        e.height = 0;
        e.channels = 0;
    }

    void retire_source_texture_resources(
        int cur_frame,
        caliper_gfx::BindGroup& group0,
        caliper_gfx::Texture& rgba_tex,
        caliper_gfx::Buffer& values_buf,
        std::shared_ptr<const void> cache_lease = {},
        std::string panel = {}, std::size_t bytes = 0) {
        if (!group0 && !rgba_tex && !values_buf)
            return;
        dying_source_textures.push_back(DyingSourceTexture{
            std::move(panel), bytes, std::move(cache_lease), cur_frame, group0, rgba_tex, values_buf});
        group0 = {};
        rgba_tex = {};
        values_buf = {};
    }

    void retire_source_texture_entry(int cur_frame, SourceTextureEntry& e) {
        const auto bytes = e.bytes();
        retire_source_texture_resources(cur_frame, e.group0, e.rgba_tex, e.values_buf, std::move(e.cache_lease), e.panel, bytes);
        e.values_buf_bytes = 0;
        e.data_digest = 0;
        e.render_digest = 0;
        e.width = 0;
        e.height = 0;
        e.channels = 0;
    }

    void collect_dying_source_textures(int cur_frame) {
        if (dying_source_textures.empty())
            return;
        std::vector<DyingSourceTexture> to_release;
        std::size_t write = 0;
        for (std::size_t i = 0; i < dying_source_textures.size(); ++i) {
            DyingSourceTexture& d = dying_source_textures[i];
            if (d.retired_frame == cur_frame || d.cache_lease.use_count() > 1) {
                if (write != i)
                    dying_source_textures[write] = d;
                ++write;
            } else {
                to_release.push_back(d);
            }
        }
        dying_source_textures.resize(write);
        if (gfx && !to_release.empty()) {
            for (DyingSourceTexture& d : to_release) {
                if (d.group0) gfx->release(d.group0);
            }
            for (DyingSourceTexture& d : to_release) {
                if (d.rgba_tex) gfx->release(d.rgba_tex);
                if (d.values_buf) gfx->release(d.values_buf);
            }
        }
    }

    void release_all_source_textures() {
        if (gfx) {
            for (DyingSourceTexture& d : dying_source_textures) {
                if (d.group0) gfx->release(d.group0);
            }
            for (DyingSourceTexture& d : dying_source_textures) {
                if (d.rgba_tex) gfx->release(d.rgba_tex);
                if (d.values_buf) gfx->release(d.values_buf);
            }
        }
        dying_source_textures.clear();
        for (auto& [k, e] : source_textures) {
            (void)k;
            release_source_texture_entry(e);
        }
        source_textures.clear();
        if (gfx) {
            if (cmap_group1) gfx->release(cmap_group1);
            if (cmap_pipeline) gfx->release(cmap_pipeline);
            if (cmap_program) gfx->release(cmap_program);
        }
        cmap_group1 = {};
        cmap_pipeline = {};
        cmap_program = {};
    }

    void evict_stale_source_textures(int cur_frame, const SourceTextureKey& keep_key) {
        collect_dying_source_textures(cur_frame);
        for (auto it = source_textures.begin(); it != source_textures.end();) {
            const bool is_keep = !(it->first < keep_key) && !(keep_key < it->first);
            if (!is_keep && it->second.cache_lease.use_count() == 1 &&
                it->second.last_used_frame != cur_frame) {
                const int last = it->second.last_used_frame;
                if ((it->second.retained && it->second.source_owner.expired()) ||
                    (!it->second.retained && (cur_frame < last || (cur_frame - last) > kSourceTextureIdleEvictFrames))) {
                    retire_source_texture_entry(cur_frame, it->second);
                    it = source_textures.erase(it);
                    continue;
                }
            }
            ++it;
        }
        auto transient_count = [&]() -> std::size_t {
            return static_cast<std::size_t>(std::count_if(source_textures.begin(), source_textures.end(),
                [](const auto& item) { return !item.second.retained; }));
        };
        while (source_textures.size() > kMaxCachedSourceTextures || transient_count() > kMaxTransientSourceTextures) {
            const bool transient_over = transient_count() > kMaxTransientSourceTextures;
            auto victim = source_textures.end();
            for (auto it = source_textures.begin(); it != source_textures.end(); ++it) {
                if (transient_over && it->second.retained) continue;
                const bool is_keep = !(it->first < keep_key) && !(keep_key < it->first);
                if (is_keep || it->second.cache_lease.use_count() > 1 ||
                    it->second.last_used_frame == cur_frame)
                    continue;
                if (victim == source_textures.end() ||
                    it->second.last_used_seq < victim->second.last_used_seq) {
                    victim = it;
                }
            }
            if (victim == source_textures.end())
                break;
            retire_source_texture_entry(cur_frame, victim->second);
            source_textures.erase(victim);
        }
    }

    bool ensure_colormap_pipeline() {
        if (cmap_program && cmap_pipeline && cmap_group1)
            return true;
        if (!ensure_backend())
            return false;
        const std::uint32_t prog_idx = static_cast<std::uint32_t>(caliper_gfx::shaders::ProgramId::colormap_texture);
        if (!cmap_program) {
            cmap_program = gfx->create_program(programs[prog_idx]);
            if (!cmap_program)
                return false;
        }
        if (!cmap_pipeline) {
            caliper_gfx::ComputePipelineDesc cd;
            cd.program = cmap_program;
            cd.entry = "cs_colormap_texture";
            cmap_pipeline = gfx->create_compute_pipeline(cd);
            if (!cmap_pipeline)
                return false;
        }
        if (!cmap_group1) {
            caliper_gfx::BindGroupDesc g1;
            g1.program = cmap_program;
            g1.group = 1;
            g1.entry_count = 1;
            g1.entries[0].binding = 1;
            g1.entries[0].buffer = caliper_gfx::kArena;
            cmap_group1 = gfx->create_bind_group(g1);
            if (!cmap_group1)
                return false;
        }
        return true;
    }

    void bind_view(SceneView& view) {
        if (active.borrowed) {
            active.saved_borrowed_state = true;
            active.prev_scale_bar = view.scale_bar_on();
            active.prev_draw_feed = view.draw_feed();
            active.prev_key_masks = view.key_masks();
        }
        view.set_scale_bar(active.opts.scale_bar.value_or(false));
        view.set_draw_feed(active.feed);
    }

    void restore_borrowed_view() {
        if (active.open && active.borrowed && active.view && active.saved_borrowed_state) {
            active.view->set_scale_bar(active.prev_scale_bar);
            active.view->set_draw_feed(active.prev_draw_feed);
            // The borrowed scene can outlive the live piece and its mask pool.
            if (piece) active.view->set_key_masks(active.prev_key_masks);
        }
        active.saved_borrowed_state = false;
    }

    SceneView* active_view() {
        if (!piece || !active.borrowed) return active.view;
        // A borrowed panel can disappear while the VM is suspended.
        SceneView* current = nullptr;
        if (!active.opts.panel.empty() && panel_scene_resolver)
            current = panel_scene_resolver(active.opts.panel).view;
        else if (!active.opts.live_scene.empty() && live_scene_resolver)
            current = live_scene_resolver(active.opts.live_scene).view;
        return current == active.view ? current : nullptr;
    }

    void evict_stale_viewports(int cur_frame, const ViewportKey& keep_key) {
        for (auto it = viewports.begin(); it != viewports.end();) {
            const bool is_keep = (it->first.panel_id == keep_key.panel_id &&
                                  it->first.viewport_id == keep_key.viewport_id);
            const bool is_active = (active.open && it->second && it->second.get() == active.entry);
            if (!is_keep && !is_active && it->second) {
                const int last = it->second->last_used_frame;
                if (cur_frame < last || (cur_frame - last) > kViewportIdleEvictFrames) {
                    it = viewports.erase(it);
                    continue;
                }
            }
            ++it;
        }
        while (viewports.size() > kMaxCachedViewports) {
            auto victim = viewports.end();
            for (auto it = viewports.begin(); it != viewports.end(); ++it) {
                const bool is_keep = (it->first.panel_id == keep_key.panel_id &&
                                      it->first.viewport_id == keep_key.viewport_id);
                const bool is_active = (active.open && it->second && it->second.get() == active.entry);
                if (is_keep || is_active || !it->second)
                    continue;
                if (victim == viewports.end() ||
                    it->second->last_used_seq < victim->second->last_used_seq) {
                    victim = it;
                }
            }
            if (victim == viewports.end())
                break;
            viewports.erase(victim);
        }
    }

    bool ensure_backend() {
        if (gfx && programs)
            return true;
        if (!opener)
            return false;
        caliper_gfx::Backend* b = nullptr;
        const caliper_gfx::ProgramDesc* p = nullptr;
        if (opener(&b, &p) && b && p) {
            gfx = b;
            programs = p;
            return true;
        }
        return false;
    }

    PickViewport pick_viewport(const ViewportEntry& vp) const {
        return {vp.marks, vp.program_paths, active.panel_id, active.rmin, active.rmax,
                active.want_w, active.want_h, active.has_pan_zoom_program, vp.is_3d,
                vp.drag_down, vp.gesture_captured_this_frame};
    }

    ViewportProjection projection(const SceneView& view) const {
        return {view, active.has_pan_zoom_program, active.rmin, active.rmax, active.want_w, active.want_h};
    }

    void draw_staged_key_highlights(
        ImDrawList* dl,
        const ViewportEntry& vp,
        const SceneView& view,
        ImVec2 p0,
        ImVec2 p1,
        const caliper_ui::UiLookColors& look,
        const std::optional<caliper_ui::UiPickData>& just_hovered,
        const std::optional<caliper_ui::UiPickData>& just_clicked) const {
        if (!dl || vp.marks.parts().empty())
            return;

        caliper_scene::Mat4 clip;
        if (!compute_viewport_clip(
                view, view.effective_camera(), active.has_pan_zoom_program, p0, p1,
                active.want_w, active.want_h, &clip, nullptr)) {
            return;
        }
        const double rect_w = std::max(1.0, static_cast<double>(p1.x - p0.x));
        const double rect_h = std::max(1.0, static_cast<double>(p1.y - p0.y));
        const ImU32 accent = look.accent ? look.accent : sternbild::col::bronze;
        const ImU32 focus = sternbild::col::focus;

        auto pick_colors = [&](bool hov, bool sel, ImU32* ring_out, ImU32* halo_out) {
            if (sel && hov) {
                *ring_out = accent;
                *halo_out = sternbild::with_alpha(focus, 110);
            } else if (sel) {
                *ring_out = accent;
                *halo_out = sternbild::with_alpha(accent, 84);
            } else {
                *ring_out = focus;
                *halo_out = sternbild::with_alpha(focus, 88);
            }
        };

        auto proj_screen = [&](double x, double y, double z, ImVec2* out_pt) -> bool {
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
                return false;
            double hp[4] = {};
            caliper_scene::transform_h(clip, {x, y, z}, hp);
            if (!std::isfinite(hp[3]) || hp[3] <= 1e-9)
                return false;
            const double nx = hp[0] / hp[3];
            const double ny = hp[1] / hp[3];
            if (!std::isfinite(nx) || !std::isfinite(ny))
                return false;
            out_pt->x = p0.x + static_cast<float>((nx + 1.0) * 0.5 * rect_w);
            out_pt->y = p0.y + static_cast<float>((1.0 - ny) * 0.5 * rect_h);
            return true;
        };

        bool pushed_clip = false;
        auto ensure_clip = [&]() {
            if (!pushed_clip) {
                dl->PushClipRect(p0, p1, true);
                pushed_clip = true;
            }
        };

        for (const auto& kv : vp.marks.parts()) {
            const StagedMarkPart& part = kv.second;
            if (!part.auto_highlight || part.key_space.empty() || part.count == 0)
                continue;

            const auto* snap = mask_state.find(part.key_space);
            const bool jh_match = just_hovered.has_value() && just_hovered->space.value_or("") == part.key_space;
            const bool jc_match = just_clicked.has_value() && just_clicked->space.value_or("") == part.key_space;
            if (!snap && !jh_match && !jc_match)
                continue;

            auto match_pick = [](const std::optional<caliper_ui::UiPickData>& d, const caliper_ui::UiPickKey& k) {
                if (!d.has_value())
                    return false;
                if (!d->keys.empty()) {
                    for (const auto& item : d->keys) {
                        if (item == k)
                            return true;
                    }
                    return false;
                }
                if (d->key.has_value())
                    return *d->key == k;
                if (d->index.has_value())
                    return caliper_ui::UiPickKey::from_int(*d->index) == k;
                return false;
            };

            if (part.is_lines && !part.strip) {
                const std::size_t seg_count = part.count / 2u;
                if (seg_count == 0)
                    continue;
                std::vector<std::tuple<std::size_t, bool, bool>> active_segs;
                if (!part.single_key.has_value() && part.keys.empty()) {
                    std::map<std::size_t, std::pair<bool, bool>> by_seg;
                    auto collect_pk = [&](const std::optional<caliper_ui::UiPickData>& d, bool is_sel) {
                        if (!d.has_value())
                            return;
                        auto add_k = [&](const caliper_ui::UiPickKey& k) {
                            if (auto iv = k.as_int(); iv.has_value() && *iv >= 0 && static_cast<std::size_t>(*iv) < part.count) {
                                const std::size_t seg = static_cast<std::size_t>(*iv) / 2u;
                                if (seg < seg_count) {
                                    auto& fl = by_seg[seg];
                                    if (is_sel) fl.second = true; else fl.first = true;
                                }
                            }
                        };
                        if (!d->keys.empty()) {
                            for (const auto& item : d->keys) add_k(item);
                        } else if (d->key.has_value()) {
                            add_k(*d->key);
                        } else if (d->index.has_value()) {
                            add_k(caliper_ui::UiPickKey::from_int(*d->index));
                        }
                    };
                    if (snap) {
                        collect_pk(snap->hovered, false);
                        collect_pk(snap->selection, true);
                    }
                    if (jh_match) collect_pk(just_hovered, false);
                    if (jc_match) collect_pk(just_clicked, true);
                    for (const auto& [seg, fl] : by_seg)
                        active_segs.emplace_back(seg, fl.first, fl.second);
                } else if (part.single_key.has_value()) {
                    const bool is_hov = (snap && snap->is_key_hovered(*part.single_key)) ||
                                        (jh_match && match_pick(just_hovered, *part.single_key));
                    const bool is_sel = (snap && snap->is_key_selected(*part.single_key)) ||
                                        (jc_match && match_pick(just_clicked, *part.single_key));
                    if (is_hov || is_sel) {
                        const std::size_t lim = std::min<std::size_t>(seg_count, 4096u);
                        for (std::size_t s = 0; s < lim; ++s)
                            active_segs.emplace_back(s, is_hov, is_sel);
                    }
                } else if (part.is_segment_keyed()) {
                    const std::size_t lim = std::min(seg_count, part.keys.size());
                    for (std::size_t s = 0; s < lim; ++s) {
                        const bool is_hov = (snap && snap->is_key_hovered(part.keys[s])) ||
                                            (jh_match && match_pick(just_hovered, part.keys[s]));
                        const bool is_sel = (snap && snap->is_key_selected(part.keys[s])) ||
                                            (jc_match && match_pick(just_clicked, part.keys[s]));
                        if (is_hov || is_sel)
                            active_segs.emplace_back(s, is_hov, is_sel);
                    }
                } else {
                    for (std::size_t s = 0; s < seg_count; ++s) {
                        const std::size_t i0 = s * 2u;
                        const std::size_t i1 = i0 + 1u;
                        const bool h0 = i0 < part.keys.size() &&
                            ((snap && snap->is_key_hovered(part.keys[i0])) ||
                             (jh_match && match_pick(just_hovered, part.keys[i0])));
                        const bool h1 = i1 < part.keys.size() &&
                            ((snap && snap->is_key_hovered(part.keys[i1])) ||
                             (jh_match && match_pick(just_hovered, part.keys[i1])));
                        const bool s0 = i0 < part.keys.size() &&
                            ((snap && snap->is_key_selected(part.keys[i0])) ||
                             (jc_match && match_pick(just_clicked, part.keys[i0])));
                        const bool s1 = i1 < part.keys.size() &&
                            ((snap && snap->is_key_selected(part.keys[i1])) ||
                             (jc_match && match_pick(just_clicked, part.keys[i1])));
                        if (h0 || h1 || s0 || s1)
                            active_segs.emplace_back(s, h0 || h1, s0 || s1);
                    }
                }
                if (active_segs.empty())
                    continue;
                ensure_clip();
                const float w = std::max(2.0f, part.size_px);
                for (const auto& [seg, is_hov, is_sel] : active_segs) {
                    const std::size_t i0 = seg * 2u;
                    const std::size_t i1 = i0 + 1u;
                    if (i1 >= part.count)
                        continue;
                    ImU32 ring = 0;
                    ImU32 halo = 0;
                    pick_colors(is_hov, is_sel, &ring, &halo);
                    const auto a = part.read_pos(i0);
                    const auto b = part.read_pos(i1);
                    ImVec2 sa, sb;
                    if (proj_screen(a[0], a[1], a[2], &sa) && proj_screen(b[0], b[1], b[2], &sb)) {
                        dl->AddLine(sa, sb, is_sel ? sternbild::with_alpha(ring, 150) : halo,
                                    is_sel ? (w + 8.0f) : (w + 5.5f));
                        dl->AddLine(sa, sb, ring, is_sel ? (w + 3.0f) : (w + 1.8f));
                        if (is_sel) {
                            dl->AddLine(sa, sb, sternbild::with_alpha(sternbild::col::parchment, 210), 1.2f);
                        }
                    }
                }
                continue;
            }

            std::vector<std::tuple<std::size_t, bool, bool>> active_indices;
            if (!part.single_key.has_value() && part.keys.empty()) {
                std::map<std::size_t, std::pair<bool, bool>> by_idx;
                auto collect_pk = [&](const std::optional<caliper_ui::UiPickData>& d, bool is_sel) {
                    if (!d.has_value())
                        return;
                    auto add_k = [&](const caliper_ui::UiPickKey& k) {
                        if (auto iv = k.as_int(); iv.has_value() && *iv >= 0 && static_cast<std::size_t>(*iv) < part.count) {
                            auto& fl = by_idx[static_cast<std::size_t>(*iv)];
                            if (is_sel) fl.second = true; else fl.first = true;
                        }
                    };
                    if (!d->keys.empty()) {
                        for (const auto& item : d->keys) add_k(item);
                    } else if (d->key.has_value()) {
                        add_k(*d->key);
                    } else if (d->index.has_value()) {
                        add_k(caliper_ui::UiPickKey::from_int(*d->index));
                    }
                };
                if (snap) {
                    collect_pk(snap->hovered, false);
                    collect_pk(snap->selection, true);
                }
                if (jh_match) collect_pk(just_hovered, false);
                if (jc_match) collect_pk(just_clicked, true);
                for (const auto& [idx, fl] : by_idx)
                    active_indices.emplace_back(idx, fl.first, fl.second);
            } else if (part.single_key.has_value()) {
                const bool is_hov = (snap && snap->is_key_hovered(*part.single_key)) ||
                                    (jh_match && match_pick(just_hovered, *part.single_key));
                const bool is_sel = (snap && snap->is_key_selected(*part.single_key)) ||
                                    (jc_match && match_pick(just_clicked, *part.single_key));
                if (is_hov || is_sel) {
                    const std::size_t lim = std::min<std::size_t>(part.count, 4096u);
                    for (std::size_t i = 0; i < lim; ++i)
                        active_indices.emplace_back(i, is_hov, is_sel);
                }
            } else {
                const std::size_t lim = std::min(part.count, part.keys.size());
                for (std::size_t i = 0; i < lim; ++i) {
                    const bool is_hov = (snap && snap->is_key_hovered(part.keys[i])) ||
                                        (jh_match && match_pick(just_hovered, part.keys[i]));
                    const bool is_sel = (snap && snap->is_key_selected(part.keys[i])) ||
                                        (jc_match && match_pick(just_clicked, part.keys[i]));
                    if (is_hov || is_sel)
                        active_indices.emplace_back(i, is_hov, is_sel);
                }
            }

            if (active_indices.empty())
                continue;

            ensure_clip();
            if (!part.is_lines) {
                const float r = std::max(4.0f, part.size_px * 0.5f);
                for (const auto& [idx, is_hov, is_sel] : active_indices) {
                    const auto pos = part.read_pos(idx);
                    ImVec2 sp;
                    if (!proj_screen(pos[0], pos[1], pos[2], &sp))
                        continue;
                    ImU32 ring = 0;
                    ImU32 halo = 0;
                    pick_colors(is_hov, is_sel, &ring, &halo);
                    if (is_sel) {
                        dl->AddCircleFilled(sp, r + 8.5f, sternbild::with_alpha(ring, 150), 24);
                        dl->AddCircle(sp, r + 5.5f, ring, 24, 2.8f);
                        dl->AddCircle(sp, r + 8.0f, sternbild::with_alpha(sternbild::col::parchment, 220), 24, 1.2f);
                    } else {
                        dl->AddCircleFilled(sp, r + 6.0f, halo, 24);
                        dl->AddCircle(sp, r + 3.5f, ring, 24, 2.0f);
                    }
                }
            } else {
                const float w = std::max(2.0f, part.size_px);
                for (const auto& [idx, is_hov, is_sel] : active_indices) {
                    ImU32 ring = 0;
                    ImU32 halo = 0;
                    pick_colors(is_hov, is_sel, &ring, &halo);
                    std::size_t i0 = idx;
                    std::size_t i1 = idx + 1;
                    if (!part.strip) {
                        i0 = idx * 2u;
                        i1 = i0 + 1u;
                    }
                    if (i0 < part.count && i1 < part.count) {
                        const auto a = part.read_pos(i0);
                        const auto b = part.read_pos(i1);
                        ImVec2 sa, sb;
                        if (proj_screen(a[0], a[1], a[2], &sa) && proj_screen(b[0], b[1], b[2], &sb)) {
                            dl->AddLine(sa, sb, is_sel ? sternbild::with_alpha(ring, 150) : halo,
                                        is_sel ? (w + 8.0f) : (w + 5.5f));
                            dl->AddLine(sa, sb, ring, is_sel ? (w + 3.0f) : (w + 1.8f));
                            if (is_sel) {
                                dl->AddLine(sa, sb, sternbild::with_alpha(sternbild::col::parchment, 210), 1.2f);
                            }
                        }
                    } else if (idx < part.count) {
                        const auto a = part.read_pos(idx);
                        ImVec2 sa;
                        if (proj_screen(a[0], a[1], a[2], &sa)) {
                            dl->AddCircleFilled(sa, w + 5.0f, halo, 20);
                            dl->AddCircle(sa, w + 3.0f, ring, 20, 2.0f);
                        }
                    }
                }
            }
        }

        if (pushed_clip)
            dl->PopClipRect();
    }
};

UiSceneHost::UiSceneHost() : impl_(std::make_unique<Impl>()) {}

UiSceneHost::~UiSceneHost() {
    reset();
}

void UiSceneHost::set_backend(caliper_gfx::Backend* gfx, const caliper_gfx::ProgramDesc* programs) {
    if (impl_->gfx != gfx || impl_->programs != programs)
        reset();
    impl_->gfx = gfx;
    impl_->programs = programs;
}

void UiSceneHost::set_backend_opener(BackendOpener opener) {
    impl_->opener = std::move(opener);
}

void UiSceneHost::set_pixel_scale(float scale) {
    impl_->pixel_scale = (scale > 0.0f && std::isfinite(scale)) ? scale : 1.0f;
}

void UiSceneHost::set_draw_feed_resolver(DrawFeedResolver fn) {
    impl_->draw_feed_resolver = std::move(fn);
}

void UiSceneHost::set_panel_scene_resolver(PanelSceneResolver fn) {
    impl_->panel_scene_resolver = std::move(fn);
}

void UiSceneHost::set_live_scene_resolver(LiveSceneResolver fn) {
    impl_->live_scene_resolver = std::move(fn);
}

void UiSceneHost::set_before_draw_hook(BeforeDrawHook fn) {
    impl_->before_draw_hook = std::move(fn);
}

void UiSceneHost::set_pre_render_writes_hook(PreRenderWritesHook fn) {
    impl_->pre_render_writes_hook = std::move(fn);
}

void UiSceneHost::set_pre_render_writes_ex_hook(PreRenderWritesExHook fn) {
    impl_->pre_render_writes_ex_hook = std::move(fn);
}

void UiSceneHost::set_key_spaces(const std::map<std::string, caliper_ui::UiKeySpaceSnapshot>* spaces) {
    impl_->mask_state.set_key_spaces(spaces, [this] { impl_->refresh_key_colors(); });
}

std::unique_ptr<UiSceneHost> UiSceneHost::make_piece_host() const {
    auto host = std::make_unique<UiSceneHost>();
    host->impl_->piece = true;
    host->set_backend_opener(impl_->opener);
    host->set_draw_feed_resolver(impl_->draw_feed_resolver);
    host->set_panel_scene_resolver(impl_->panel_scene_resolver);
    host->set_live_scene_resolver(impl_->live_scene_resolver);
    return host;
}

void UiSceneHost::reset() {
    retire_piece();
    impl_->release_all_source_textures();
}

void UiSceneHost::retire_piece() {
    // Cached image leases can still belong to the last complete body.
    // Camera gestures, readbacks and staged marks belong to the old VM.
    impl_->mask_state.retire_piece();
    impl_->restore_borrowed_view();
    impl_->active = Impl::ActiveViewport{};
    impl_->next_suppress_left_drag = false;
    impl_->viewport_texture_lease.reset();
    impl_->viewports.clear();
    impl_->mask_state.release();
    begin_panel_frame();
}

void UiSceneHost::track_key_highlight(std::string_view space, const caliper_ui::UiPickKey& key,
                                     std::function<void(bool, bool)> update) {
    impl_->mask_state.track_key_highlight(space, key, std::move(update));
}

caliper_draw::KeyMasks* UiSceneHost::ensure_key_masks() {
    if (!key_masks() && impl_->ensure_backend())
        impl_->mask_state.open(*impl_->gfx, impl_->programs);
    return key_masks();
}

bool UiSceneHost::begin_key_mask_frame() {
    return impl_->mask_state.begin_key_mask_frame();
}

void UiSceneHost::finish_key_mask_frame(bool commit) {
    impl_->mask_state.finish_key_mask_frame(commit, [this] { impl_->refresh_key_colors(); });
}

void UiSceneHost::skip_key_mask_merge(const std::set<std::string>& spaces) {
    impl_->mask_state.skip_key_mask_merge(spaces);
}

std::set<std::string> UiSceneHost::mutated_key_mask_spaces() const {
    return impl_->mask_state.mutated_key_mask_spaces();
}

std::shared_ptr<const void> UiSceneHost::capture_key_mask_selection(const std::string& space) {
    return impl_->mask_state.capture_key_mask_selection(space);
}

void UiSceneHost::apply_captured_key_mask(const std::string& space,
                                          const std::shared_ptr<const void>& capture) {
    ensure_key_masks();
    impl_->mask_state.apply_captured_key_mask(space, capture, [this] { impl_->refresh_key_colors(); });
}

std::uint64_t UiSceneHost::key_mask_readback_bytes() const {
    return impl_->mask_state.key_mask_readback_bytes();
}

std::uint64_t UiSceneHost::key_mask_memory() const {
    return impl_->mask_state.key_mask_memory();
}

void UiSceneHost::flush_key_masks() {
    impl_->mask_state.flush([this] { impl_->refresh_key_colors(); });
}

caliper_draw::KeyMasks* UiSceneHost::key_masks() const {
    return impl_->mask_state.get();
}

std::shared_ptr<const caliper_pick::MaskSnapshot> UiSceneHost::key_mask_snapshot(std::string_view space) {
    return impl_->mask_state.key_mask_snapshot(space);
}

void UiSceneHost::merge_key_masks(std::map<std::string, caliper_ui::UiKeySpaceSnapshot>* spaces) {
    impl_->mask_state.merge_key_masks(spaces);
}

SceneView* UiSceneHost::viewport_scene(const std::string& panel_id, const std::string& viewport_id) const {
    const auto it = impl_->viewports.find(Impl::ViewportKey{panel_id, viewport_id});
    if (it == impl_->viewports.end() || !it->second)
        return nullptr;
    return it->second->owned_view.get();
}

bool UiSceneHost::has_pending_click_pick() const {
    for (const auto& [key, vp] : impl_->viewports) {
        (void)key;
        if (vp && vp->picks.has_pending_click())
            return true;
    }
    return false;
}

std::optional<caliper_ui::UiRegionGesture> UiSceneHost::viewport_region_gesture(
    const std::string& panel_id,
    const std::string& viewport_id) const {
    const auto it = impl_->viewports.find(Impl::ViewportKey{panel_id, viewport_id});
    if (it == impl_->viewports.end() || !it->second)
        return std::nullopt;
    return it->second->last_region_gesture;
}

std::vector<caliper::BoundSource> UiSceneHost::panel_sources(std::string_view panel) const {
    auto* feed = impl_->draw_feed_resolver ? impl_->draw_feed_resolver(std::string(panel)) : nullptr;
    return feed ? feed->sources() : std::vector<caliper::BoundSource>{};
}

std::vector<caliper::BoundSource> UiSceneHost::frame_sources() const {
    if (impl_->piece && impl_->retained_sources) {
        auto states = impl_->retained_sources->states;
        states.insert(states.end(), impl_->frame_sources.begin(), impl_->frame_sources.end());
        return states;
    }
    return impl_->retained_sources ? impl_->retained_sources->states : impl_->frame_sources;
}

std::vector<caliper::BoundSource> UiSceneHost::current_sources(std::shared_ptr<const SourceSnapshot> snapshot) const {
    std::vector<caliper::BoundSource> out;
    const auto retained = std::dynamic_pointer_cast<const Impl::Sources>(std::move(snapshot));
    if (!retained) return out;
    for (const auto& panel : retained->panels) {
        const auto current = panel_sources(panel);
        out.insert(out.end(), current.begin(), current.end());
    }
    return out;
}

std::shared_ptr<const caliper_ui::UiSceneProvider::SourceSnapshot> UiSceneHost::snapshot_sources(std::string_view panel) const {
    if (impl_->borrowed_entities) return {};
    if (impl_->retained_sources) return impl_->retained_sources;
    auto out = std::make_shared<Impl::Sources>();
    out->states = impl_->frame_sources;
    out->panels = impl_->frame_panels;
    out->panels.insert(std::string(panel));
    auto feeds = impl_->frame_feeds;
    if (auto* feed = impl_->draw_feed_resolver ? impl_->draw_feed_resolver(std::string(panel)) : nullptr)
        feeds.insert(feed);
    for (auto* feed : feeds) {
        auto retained = feed->snapshot();
        if (!retained && !feed->sources().empty()) return {};
        if (retained) out->feeds.emplace(feed, std::move(retained));
    }
    return out;
}

void UiSceneHost::use_source_snapshot(std::shared_ptr<const SourceSnapshot> snapshot) {
    impl_->retained_sources = std::dynamic_pointer_cast<const Impl::Sources>(std::move(snapshot));
}

void UiSceneHost::begin_panel_frame() {
    impl_->panel_gpu_work = false;
    impl_->source_texture_guard = false;
    impl_->frame_sources.clear();
    impl_->frame_feeds.clear();
    impl_->frame_panels.clear();
    impl_->retained_sources.reset();
    impl_->borrowed_entities = false;
}

void UiSceneHost::set_source_texture_budget(std::size_t bytes) { impl_->source_texture_budget = bytes; }
bool UiSceneHost::source_texture_guard_exceeded() const { return impl_->source_texture_guard; }
std::size_t UiSceneHost::source_texture_memory(std::string_view panel) const {
    std::size_t bytes = 0;
    for (const auto& [key, entry] : impl_->source_textures)
        if (key.panel_id == panel) bytes += entry.bytes();
    for (const auto& entry : impl_->dying_source_textures)
        if (entry.panel == panel) bytes += entry.bytes;
    return bytes;
}

std::function<bool()> UiSceneHost::end_panel_frame() {
    if (!impl_->panel_gpu_work || !impl_->gfx) return {};
    auto* gfx = impl_->gfx;
    const auto serial = gfx->submit(caliper_gfx::Frame{});
    return [gfx, serial] { return serial != 0 && gfx->completed(serial); };
}

caliper_ui::UiSceneProvider::BeginResult UiSceneHost::begin_viewport(
    std::string_view panel_id,
    std::string_view viewport_id,
    ImVec2 rmin,
    ImVec2 rmax,
    const caliper_ui::UiSceneOpts& opts,
    const caliper_ui::UiCanvasInput& canvas_input,
    const caliper_ui::UiLookColors& look) {
    BeginResult res;
    res.ok = false;
    res.input.canvas = canvas_input;

    const float rect_w = rmax.x - rmin.x;
    const float rect_h = rmax.y - rmin.y;
    if (rect_w < 2.0f || rect_h < 2.0f)
        return res;

    const int cur_frame = ImGui::GetCurrentContext() ? caliper_ui::UiPieceRenderOwner::frame() : ++impl_->fallback_frame;
    impl_->collect_dying_source_textures(cur_frame);
    Impl::ViewportKey key{std::string(panel_id), std::string(viewport_id)};
    impl_->evict_stale_viewports(cur_frame, key);
    std::unique_ptr<Impl::ViewportEntry>& slot = impl_->viewports[key];
    if (!slot)
        slot = std::make_unique<Impl::ViewportEntry>();
    Impl::ViewportEntry& vp = *slot;
    vp.last_used_frame = cur_frame;
    vp.last_used_seq = ++impl_->use_seq;
    impl_->evict_stale_viewports(cur_frame, key);

    // Resolve view source and draw feed.
    SceneView* view = nullptr;
    caliper_draw::DrawFeed* base_feed = nullptr;
    bool borrowed = false;

    if (!opts.panel.empty()) {
        borrowed = true;
        if (impl_->panel_scene_resolver) {
            BorrowedScene b = impl_->panel_scene_resolver(opts.panel);
            view = b.view;
            vp.program_paths = std::move(b.program_paths);
            base_feed = b.feed;
            impl_->borrowed_entities |= !b.sources.empty();
            impl_->frame_sources.insert(impl_->frame_sources.end(), b.sources.begin(), b.sources.end());
        }
    } else if (!opts.live_scene.empty()) {
        borrowed = true;
        if (impl_->live_scene_resolver) {
            BorrowedScene b = impl_->live_scene_resolver(opts.live_scene);
            view = b.view;
            vp.program_paths = std::move(b.program_paths);
        }
    } else {
        if (!vp.owned_view) {
            if (impl_->ensure_backend()) {
                auto owned = std::make_unique<SceneView>(*impl_->gfx, impl_->programs);
                std::string err;
                if (owned->init(&err)) {
                    vp.owned_view = std::move(owned);
                    vp.described = false;
                    vp.camera_initialized = false;
                    vp.marks.reset_paths();
                }
            }
        }
        view = vp.owned_view.get();
        if (impl_->draw_feed_resolver)
            base_feed = impl_->draw_feed_resolver(key.panel_id);
    }

    if (base_feed && impl_->retained_sources) {
        if (impl_->piece && !opts.panel.empty() && !impl_->retained_sources->panels.count(opts.panel)) {
            // A script can name another panel for the first time in begin_viewport.
            auto sources = std::make_shared<Impl::Sources>(*impl_->retained_sources);
            sources->panels.insert(opts.panel);
            if (auto feed = base_feed->snapshot()) {
                const auto states = feed->sources();
                sources->states.insert(sources->states.end(), states.begin(), states.end());
                sources->feeds.emplace(base_feed, std::move(feed));
            }
            impl_->retained_sources = std::move(sources);
        }
        const auto found = impl_->retained_sources->feeds.find(base_feed);
        base_feed = found != impl_->retained_sources->feeds.end() ? found->second.get() : nullptr;
    }
    if (base_feed) {
        impl_->frame_panels.insert(opts.panel.empty() ? key.panel_id : opts.panel);
        impl_->frame_feeds.insert(base_feed);
        const auto sources = base_feed->sources();
        impl_->frame_sources.insert(impl_->frame_sources.end(), sources.begin(), sources.end());
    }
    caliper_draw::DrawFeed* effective_feed = base_feed;
    bool has_pan_zoom_program = false;
    bool has_orbit_program = false;
#if defined(CALIPER_HAVE_DRAW)
    if (base_feed && !opts.program.empty()) {
        vp.filtered_feed.configure(base_feed, opts.program);
        effective_feed = &vp.filtered_feed;
    }
    if (effective_feed) {
        for (const caliper_draw::PanelProgram& p : effective_feed->programs()) {
            if (!p.refused.ok() || !p.piece.draw.has_value())
                continue;
            const auto mode = p.piece.draw->camera;
            if (mode == caliper_builder::blueprint::CameraMode::pan_zoom)
                has_pan_zoom_program = true;
            else if (mode == caliper_builder::blueprint::CameraMode::orbit)
                has_orbit_program = true;
        }
    }
#endif

    const float scale = impl_->pixel_scale > 0.0f ? impl_->pixel_scale : 1.0f;
    int want_w = std::clamp(static_cast<int>(std::round(rect_w * scale)), 1, kMaxViewportTargetPx);
    int want_h = std::clamp(static_cast<int>(std::round(rect_h * scale)), 1, kMaxViewportTargetPx);
    if (view && view->has_target() &&
        std::abs(want_w - static_cast<int>(view->width())) <= kViewportResizeHysteresisPx &&
        std::abs(want_h - static_cast<int>(view->height())) <= kViewportResizeHysteresisPx) {
        want_w = static_cast<int>(view->width());
        want_h = static_cast<int>(view->height());
    }

    if (view) {
        if (vp.picks.adopt_view_serial(view->serial())) {
            vp.drag_down = false;
            vp.press = {};
        }

        if (!borrowed) {
            const bool want_3d = (opts.camera == "orbit") || (opts.camera.empty() && has_orbit_program);
            const std::string want_up = (opts.up == "z") ? "+z" : "+y";
            if (!vp.described || vp.is_3d != want_3d || vp.up_applied != want_up) {
                caliper_net::wire::SceneView desc;
                desc.space = want_3d ? CALIPER_NET_SPACE_3D : CALIPER_NET_SPACE_2D;
                desc.up = want_up;
                view->describe(desc);
                vp.described = true;
                vp.is_3d = want_3d;
                vp.up_applied = want_up;
                vp.camera_initialized = false;
                vp.marks.reset_paths();
            }

            if (!vp.camera_initialized || opts.lock_view) {
                const caliper_scene::ViewCamera cam =
                    build_initial_camera(opts, vp.is_3d, has_pan_zoom_program);
                vp.initial_camera = cam;
                if (!vp.camera_initialized || !same_camera(view->camera(), cam) || !view->moved())
                    view->restore_camera(cam, /*moved=*/true);
                vp.camera_initialized = true;
            }
        } else if (opts.lock_view || (!vp.camera_initialized && has_explicit_camera_opts(opts))) {
            const bool want_3d = (opts.camera == "orbit") ||
                                 (opts.camera.empty() && view->tree().space() == caliper_scene::Space::k3D);
            const caliper_scene::ViewCamera cam =
                build_initial_camera(opts, want_3d, has_pan_zoom_program);
            vp.initial_camera = cam;
            if (!vp.camera_initialized || !same_camera(view->camera(), cam))
                view->restore_camera(cam, /*moved=*/true);
            vp.camera_initialized = true;
        }

        // Interactive camera input (skipped when interactive == false or lock_view == true).
        const bool suppress_left_drag = impl_->next_suppress_left_drag;
        impl_->next_suppress_left_drag = false;
        vp.gesture_captured_this_frame = false;
        const bool interactive = opts.interactive.value_or(true) && !opts.lock_view;
        if (interactive) {
            const ImGuiIO& io = ImGui::GetIO();
            const bool valid = ImGui::IsMousePosValid(&io.MousePos);
            if (ImGui::IsItemActivated() && valid) {
                const int clicked_button = ImGui::IsMouseClicked(ImGuiMouseButton_Right)    ? 1
                                         : ImGui::IsMouseClicked(ImGuiMouseButton_Middle) ? 2
                                                                                          : 0;
                if (!(suppress_left_drag && clicked_button == 0)) {
                    vp.drag_down = true;
                    vp.drag_button = clicked_button;
                    vp.press = {};
                    camera_press_begin(vp.press, ScenePress{*view}, io.MousePos.x, io.MousePos.y);
                }
            }
            const bool is_pan =
                vp.drag_button != 0 || io.KeyAlt || io.KeyCtrl ||
                std::holds_alternative<caliper_scene::PanZoom>(view->camera());
            ScenePress press_view{*view, rect_h, is_pan};
            if (vp.drag_down) {
                const bool released = !ImGui::IsMouseDown(vp.drag_button);
                camera_press_input(vp.press, press_view, vp.drag_button, released);
                if (released)
                    vp.drag_down = false;
            }
            if (canvas_input.hovered && canvas_input.wheel != 0.0f) {
                const float mx = (canvas_input.x / rect_w) * 2.0f - 1.0f;
                const float my = 1.0f - (canvas_input.y / rect_h) * 2.0f;
                camera_press_change(vp.press, press_view, [&] {
                    view->zoom(canvas_input.wheel, mx, my, rect_w, rect_h);
                });
            }
            if (canvas_input.double_clicked.left && !suppress_left_drag) {
                camera_press_change(vp.press, press_view, [&] {
                    if (!borrowed && has_explicit_camera_opts(opts))
                        view->restore_camera(vp.initial_camera, /*moved=*/true);
                    else
                        view->fit();
                });
            }
        } else {
            vp.drag_down = false;
            vp.press = {};
        }
    } else {
        impl_->next_suppress_left_drag = false;
        vp.gesture_captured_this_frame = false;
    }

    vp.marks.begin_frame();

    impl_->active = Impl::ActiveViewport{};
    impl_->active.open = true;
    impl_->active.panel_id = std::string(panel_id);
    impl_->active.entry = &vp;
    impl_->active.view = view;
    impl_->active.borrowed = borrowed;
    impl_->active.feed = effective_feed;
    impl_->active.has_pan_zoom_program = has_pan_zoom_program;
    impl_->active.has_orbit_program = has_orbit_program;
    impl_->active.rmin = rmin;
    impl_->active.rmax = rmax;
    impl_->active.want_w = want_w;
    impl_->active.want_h = want_h;
    impl_->active.opts = opts;
    impl_->active.canvas_input = canvas_input;
    impl_->active.look = look;

    // Poll any in-flight GPU pick from the previous frame before scene.input() is read.
    if (view) {
        impl_->bind_view(*view);
        view->poll();
        if (!canvas_input.hovered)
            vp.picks.cancel_pending_hover_pick(*view);
        vp.picks.poll_pending_pick(*view, impl_->pick_viewport(vp));
    }

    res.ok = true;
    res.input.canvas = canvas_input;
    res.input.pick = vp.picks.click();
    res.input.hover_pick = vp.picks.hover();
    if (impl_->piece) impl_->restore_borrowed_view();
    return res;
}

void UiSceneHost::stage_points(std::string_view part_id, const caliper_ui::UiScenePoints& pts) {
    if (!impl_->active.open || !impl_->active.entry || !impl_->active.view || impl_->active.borrowed)
        return;
    Impl::ViewportEntry& vp = *impl_->active.entry;
    vp.marks.stage_points(*impl_->active.view, vp.is_3d, impl_->active.look, part_id, pts);
}

void UiSceneHost::stage_lines(std::string_view part_id, const caliper_ui::UiSceneLines& lines) {
    if (!impl_->active.open || !impl_->active.entry || !impl_->active.view || impl_->active.borrowed)
        return;
    Impl::ViewportEntry& vp = *impl_->active.entry;
    vp.marks.stage_lines(*impl_->active.view, vp.is_3d, impl_->active.look, part_id, lines);
}

void UiSceneHost::stage_points_source(
    std::string_view part_id,
    const caliper_ui::UiSceneSourcePoints& pts) {
    if (!impl_->active.open || !impl_->active.entry || !impl_->active.view || impl_->active.borrowed)
        return;
    Impl::ViewportEntry& vp = *impl_->active.entry;
    vp.marks.stage_points_source(*impl_->active.view, vp.is_3d, impl_->active.look, part_id, pts);
}

void UiSceneHost::stage_lines_source(
    std::string_view part_id,
    const caliper_ui::UiSceneSourceLines& lines) {
    if (!impl_->active.open || !impl_->active.entry || !impl_->active.view || impl_->active.borrowed)
        return;
    Impl::ViewportEntry& vp = *impl_->active.entry;
    vp.marks.stage_lines_source(*impl_->active.view, vp.is_3d, impl_->active.look, part_id, lines);
}

UiSceneHost::ResolvedTexture UiSceneHost::resolve_source_texture(
    std::string_view panel_id,
    std::string_view widget_id,
    const caliper_ui::UiSourceImageRequest& req) {
    ResolvedTexture empty;
    if (!impl_->ensure_backend())
        return empty;

    int width = 0;
    int height = 0;
    int channels = 0;
    bool chw = false;
    if (!caliper_ui::parse_ui_source_image_dims(
            req.source, /*scalar_only=*/false, &width, &height, &channels, &chw)) {
        return empty;
    }
    const std::size_t npix = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    const std::size_t esz = caliper_ui::ui_raw_dtype_size(req.source.dtype);
    if (npix == 0 || esz == 0 || !req.source.data ||
        static_cast<std::size_t>(width) > caliper_ui::limits::kSourceTextureSideMax ||
        static_cast<std::size_t>(height) > caliper_ui::limits::kSourceTextureSideMax ||
        npix > caliper_ui::limits::kSourceTextureTexelsMax) {
        return empty;
    }

    const int cur_frame = ImGui::GetCurrentContext() ? caliper_ui::UiPieceRenderOwner::frame() : ++impl_->fallback_frame;
    std::uint64_t data_digest = fnv1a_init();
    fnv1a_mix_bytes(data_digest, req.source.source_id.data(), req.source.source_id.size());
    // Preparation can assign a new serial to the same immutable history bytes.
    // Owned versions use their storage identity and step instead.
    if (!req.source.owner) fnv1a_mix(data_digest, req.source.serial);
    fnv1a_mix(data_digest, req.source.step);
    const std::uintptr_t bytes_ptr = reinterpret_cast<std::uintptr_t>(req.source.data);
    fnv1a_mix(data_digest, bytes_ptr);
    fnv1a_mix(data_digest, req.source.byte_len);
    const std::uint8_t dt_u8 = static_cast<std::uint8_t>(req.source.dtype);
    fnv1a_mix(data_digest, dt_u8);
    fnv1a_mix(data_digest, width);
    fnv1a_mix(data_digest, height);
    fnv1a_mix(data_digest, channels);
    fnv1a_mix(data_digest, chw);
    fnv1a_mix(data_digest, req.col_major);

    std::uint64_t version = data_digest;
    fnv1a_mix_bytes(version, req.colormap.data(), req.colormap.size());
    fnv1a_mix(version, req.min_val.has_value());
    fnv1a_mix(version, req.min_val.value_or(0));
    fnv1a_mix(version, req.max_val.has_value());
    fnv1a_mix(version, req.max_val.value_or(0));
    const Impl::SourceTextureKey key{std::string(panel_id), std::string(widget_id), req.source.owner ? version : 0};
    impl_->evict_stale_source_textures(cur_frame, key);
    auto found = impl_->source_textures.find(key);
    if (found == impl_->source_textures.end() && req.source.owner) {
        // Range and colormap edits reuse an unleased rendering of the same source.
        // Only history versions need persistent allocations, not every intermediate style.
        const auto reusable = std::find_if(impl_->source_textures.begin(), impl_->source_textures.end(),
            [&](const auto& item) {
                const auto& e = item.second;
                return item.first.panel_id == key.panel_id && item.first.widget_id == key.widget_id &&
                    e.retained && !e.source_owner.expired() && e.data_digest == data_digest &&
                    e.cache_lease.use_count() == 1 && e.last_used_frame != cur_frame;
            });
        if (reusable != impl_->source_textures.end()) {
            auto node = impl_->source_textures.extract(reusable);
            node.key() = key;
            found = impl_->source_textures.insert(std::move(node)).position;
        }
    }
    if (found != impl_->source_textures.end() && found->second.retained && found->second.source_owner.expired()) {
        impl_->retire_source_texture_entry(cur_frame, found->second);
        impl_->source_textures.erase(found);
        found = impl_->source_textures.end();
    }
    // Replaced allocations stay alive until their draw lists release them.
    // Count the allocation peak, including those retired textures and buffers.
    const auto* previous = found == impl_->source_textures.end() ? nullptr : &found->second;
    std::size_t wanted = (!previous || !previous->rgba_tex || previous->width != width || previous->height != height)
        ? npix * 4u : 0;
    if (channels == 1 && (!previous || !previous->values_buf || previous->values_buf_bytes != npix * sizeof(float)))
        wanted += npix * sizeof(float);
    std::size_t resident_bytes = 0;
    for (const auto& [unused, cached] : impl_->source_textures) resident_bytes += cached.bytes();
    for (const auto& cached : impl_->dying_source_textures) resident_bytes += cached.bytes;
    const auto panel_bytes = source_texture_memory(panel_id);
    if ((!previous && impl_->source_textures.size() >= kMaxCachedSourceTextures) ||
        wanted > kSourceTextureCacheBytes || resident_bytes > kSourceTextureCacheBytes - wanted ||
        wanted > impl_->source_texture_budget || panel_bytes > impl_->source_texture_budget - wanted) {
        impl_->source_texture_guard = true;
        return empty;
    }
    Impl::SourceTextureEntry& e = impl_->source_textures[key];
    e.panel = panel_id;
    e.source_owner = req.source.owner;
    e.retained = bool(req.source.owner);
    e.last_used_frame = cur_frame;
    e.last_used_seq = ++impl_->use_seq;
    impl_->evict_stale_source_textures(cur_frame, key);

    const bool tex_size_changed = (!e.rgba_tex || e.width != width || e.height != height);
    const auto previous_render_digest = e.render_digest;
    if (tex_size_changed) {
        caliper_gfx::Buffer keep_buf;
        const auto bytes = e.rgba_tex ? std::size_t(e.width) * e.height * 4 : 0;
        impl_->retire_source_texture_resources(cur_frame, e.group0, e.rgba_tex, keep_buf, std::move(e.cache_lease), e.panel, bytes);
        e.cache_lease = std::make_shared<int>(0);
        e.rgba_tex = impl_->gfx->create_texture({
            static_cast<std::uint32_t>(width),
            static_cast<std::uint32_t>(height),
            caliper_gfx::Format::RGBA8Unorm,
            caliper_gfx::kSampled | caliper_gfx::kStorageTex | caliper_gfx::kCopyDstTex,
            "ui_source_tex",
        });
        if (!e.rgba_tex)
            return empty;
        e.width = width;
        e.height = height;
        e.render_digest = 0;
    }

    if (channels == 1) {
        if (!impl_->ensure_colormap_pipeline())
            return empty;

        const std::size_t need_bytes = npix * sizeof(float);
        bool buf_recreated = false;
        if (!e.values_buf || e.values_buf_bytes != need_bytes) {
            caliper_gfx::Texture keep_tex;
            impl_->retire_source_texture_resources(cur_frame, e.group0, keep_tex, e.values_buf, {}, e.panel, e.values_buf_bytes);
            e.values_buf = impl_->gfx->create_buffer({
                need_bytes,
                caliper_gfx::kStorage | caliper_gfx::kCopyDst,
                false,
                "ui_source_values",
            });
            if (!e.values_buf)
                return empty;
            e.values_buf_bytes = need_bytes;
            e.data_digest = 0;
            buf_recreated = true;
        }

        if (e.data_digest != data_digest || e.channels != 1 || buf_recreated) {
            caliper_load::Span upload{"gpu.upload", req.source.source_id};
            float auto_lo = std::numeric_limits<float>::infinity();
            float auto_hi = -std::numeric_limits<float>::infinity();

            if (req.source.dtype == caliper_ui::UiRawDType::f32 && !req.col_major) {
                const float* src_f32 = reinterpret_cast<const float*>(req.source.data);
                for (std::size_t i = 0; i < npix; ++i) {
                    const float v = src_f32[i];
                    if (std::isfinite(v)) {
                        if (v < auto_lo) auto_lo = v;
                        if (v > auto_hi) auto_hi = v;
                    }
                }
                if (!impl_->gfx->write_buffer(e.values_buf, 0, src_f32, need_bytes))
                    return empty;
            } else {
                std::vector<float> tmp(npix);
                for (int r = 0; r < height; ++r) {
                    for (int c = 0; c < width; ++c) {
                        const std::size_t src_idx = req.col_major
                            ? (static_cast<std::size_t>(c) * static_cast<std::size_t>(height) + static_cast<std::size_t>(r))
                            : (static_cast<std::size_t>(r) * static_cast<std::size_t>(width) + static_cast<std::size_t>(c));
                        const float v = static_cast<float>(
                            caliper_ui::ui_raw_read_scalar(req.source.data + src_idx * esz, req.source.dtype));
                        const std::size_t dst_idx =
                            static_cast<std::size_t>(r) * static_cast<std::size_t>(width) + static_cast<std::size_t>(c);
                        tmp[dst_idx] = v;
                        if (std::isfinite(v)) {
                            if (v < auto_lo) auto_lo = v;
                            if (v > auto_hi) auto_hi = v;
                        }
                    }
                }
                if (!impl_->gfx->write_buffer(e.values_buf, 0, tmp.data(), need_bytes))
                    return empty;
            }

            if (!std::isfinite(auto_lo) || !std::isfinite(auto_hi)) {
                auto_lo = 0.0f;
                auto_hi = 1.0f;
            } else if (auto_lo == auto_hi) {
                auto_lo -= 0.5f;
                auto_hi += 0.5f;
            }
            e.auto_vmin = auto_lo;
            e.auto_vmax = auto_hi;
            e.data_digest = data_digest;
            e.channels = 1;
            e.render_digest = 0;
        }

        if (!e.group0) {
            caliper_gfx::BindGroupDesc g0;
            g0.program = impl_->cmap_program;
            g0.group = 0;
            g0.entry_count = 3;
            g0.entries[0].binding = 0;
            g0.entries[0].buffer = caliper_gfx::kArena;
            g0.entries[1].binding = 1;
            g0.entries[1].buffer = e.values_buf;
            g0.entries[2].binding = 2;
            g0.entries[2].texture = e.rgba_tex;
            e.group0 = impl_->gfx->create_bind_group(g0);
            if (!e.group0)
                return empty;
        }

        const int32_t cmap_raw = req.colormap.empty() ? 0 : caliper_ui::lookup_ui_colormap_id(req.colormap);
        const int32_t cmap_id = cmap_raw >= 0 ? cmap_raw : 0;
        float eff_vmin = req.min_val.has_value() ? static_cast<float>(*req.min_val) : e.auto_vmin;
        float eff_vmax = req.max_val.has_value() ? static_cast<float>(*req.max_val) : e.auto_vmax;
        if (!std::isfinite(eff_vmin) || !std::isfinite(eff_vmax)) {
            eff_vmin = 0.0f;
            eff_vmax = 1.0f;
        } else if (eff_vmin == eff_vmax) {
            eff_vmin -= 0.5f;
            eff_vmax += 0.5f;
        }

        std::uint64_t render_digest = data_digest;
        fnv1a_mix(render_digest, cmap_id);
        const std::uint32_t lo_bits = float_bits(eff_vmin);
        const std::uint32_t hi_bits = float_bits(eff_vmax);
        fnv1a_mix(render_digest, lo_bits);
        fnv1a_mix(render_digest, hi_bits);

        if (e.render_digest != render_digest) {
            const caliper_gfx::shaders::Cmap* block = impl_->cmap_keys.block(cmap_id, eff_vmin, eff_vmax);
            if (!block)
                block = impl_->cmap_keys.block(0, eff_vmin, eff_vmax);
            if (!block)
                return empty;
            caliper_gfx::Frame f;
            const caliper_gfx::shaders::TexParams tp{
                static_cast<std::uint32_t>(width),
                static_cast<std::uint32_t>(height),
                0u,
                static_cast<std::uint32_t>(width),
            };
            const std::uint32_t offsets[2] = {
                f.uniform(&tp, sizeof(tp)),
                f.uniform(block, sizeof(*block)),
            };
            const caliper_gfx::BindGroup groups[2] = {e.group0, impl_->cmap_group1};
            const std::uint32_t prog_idx =
                static_cast<std::uint32_t>(caliper_gfx::shaders::ProgramId::colormap_texture);
            const std::uint16_t* wg =
                caliper_gfx::shaders::kProgramDescriptions[prog_idx].entries[0].workgroup_size;
            f.dispatch(
                impl_->cmap_pipeline,
                groups,
                offsets,
                (static_cast<std::uint32_t>(width) + wg[0] - 1u) / wg[0],
                (static_cast<std::uint32_t>(height) + wg[1] - 1u) / wg[1],
                1u);
            if (impl_->gfx->submit(std::move(f)) == 0)
                return empty;
            e.render_digest = render_digest;
        }
    } else {
        if (e.data_digest != data_digest || e.channels != channels || e.render_digest != data_digest) {
            caliper_load::Span upload{"gpu.upload", req.source.source_id};
            const std::uint32_t row_bytes = static_cast<std::uint32_t>(width) * 4u;
            if (!chw && channels == 4 && req.source.dtype == caliper_ui::UiRawDType::u8) {
                if (!impl_->gfx->write_texture(e.rgba_tex, req.source.data, row_bytes))
                    return empty;
            } else {
                std::vector<std::uint8_t> rgba(npix * 4u, 255u);
                const bool is_float = caliper_ui::ui_raw_dtype_is_float(req.source.dtype);
                for (std::size_t p = 0; p < npix; ++p) {
                    std::uint8_t px[4] = {0u, 0u, 0u, 255u};
                    for (int ch = 0; ch < channels; ++ch) {
                        const std::size_t elem_idx = chw
                            ? (static_cast<std::size_t>(ch) * npix + p)
                            : (p * static_cast<std::size_t>(channels) + static_cast<std::size_t>(ch));
                        px[ch] = to_u8_channel(
                            caliper_ui::ui_raw_read_scalar(req.source.data + elem_idx * esz, req.source.dtype),
                            is_float);
                    }
                    std::memcpy(rgba.data() + p * 4u, px, 4u);
                }
                if (!impl_->gfx->write_texture(e.rgba_tex, rgba.data(), row_bytes))
                    return empty;
            }
            e.data_digest = data_digest;
            e.render_digest = data_digest;
            e.channels = channels;
        }
    }

    const std::uint64_t tid = impl_->gfx->imgui_texture_id(e.rgba_tex);
    impl_->panel_gpu_work |= tex_size_changed || e.render_digest != previous_render_digest;
    if (tid == 0)
        return empty;
    return ResolvedTexture{static_cast<ImTextureID>(tid), width, height, e.cache_lease};
}

std::unique_ptr<const caliper_ui::UiPieceProjection> UiSceneHost::piece_projection() const {
    // A borrowed view can change between requests on behalf of another panel.
    const auto& active = impl_->active;
    if (!active.open || active.borrowed || !active.view) return {};
    return std::make_unique<ViewportProjection>(impl_->projection(*active.view));
}

std::pair<float, float> UiSceneHost::world_to_pixels(double x, double y, double z) const {
    if (!impl_->active.open || !impl_->active_view())
        return {0.0f, 0.0f};
    return impl_->projection(*impl_->active.view).world_to_pixels(x, y, z);
}

std::tuple<double, double, double> UiSceneHost::pixels_to_world(float px, float py, double z) const {
    if (!impl_->active.open || !impl_->active_view())
        return {0.0, 0.0, z};
    return impl_->projection(*impl_->active.view).pixels_to_world(px, py, z);
}

void UiSceneHost::pre_render_writes(
    std::string_view panel_id,
    const std::vector<caliper_ui::UiStateWrite>& state_writes,
    const std::optional<caliper_ui::UiPickWrite>& pick_write,
    const std::vector<caliper_ui::UiCursorWrite>& cursor_writes) {
    if (impl_->pre_render_writes_hook)
        impl_->pre_render_writes_hook(std::string(panel_id), state_writes, pick_write, cursor_writes);
}

void UiSceneHost::set_next_suppress_left_drag(bool suppress) {
    impl_->next_suppress_left_drag = suppress;
}

void UiSceneHost::suppress_left_drag_camera() {
    if (!impl_->active.open || !impl_->active.entry)
        return;
    Impl::ViewportEntry& vp = *impl_->active.entry;
    vp.gesture_captured_this_frame = true;
    if (vp.drag_down && vp.drag_button == 0) {
        if (impl_->active_view() && vp.press.down) {
            const float rect_h = std::max(1.0f, impl_->active.rmax.y - impl_->active.rmin.y);
            ScenePress press_view{*impl_->active.view, rect_h, false};
            press_view.restore(vp.press.base);
        }
        vp.drag_down = false;
        vp.press = {};
    }
}

void UiSceneHost::stage_region_gesture(const caliper_ui::UiRegionGesture& gesture) {
    if (!impl_->active.open || !impl_->active.entry)
        return;
    impl_->active.entry->last_region_gesture = gesture;
    if (gesture.active || gesture.released || gesture.cancelled)
        impl_->active.entry->gesture_captured_this_frame = true;
}

std::shared_ptr<const void> UiSceneHost::take_viewport_texture_lease() {
    return std::exchange(impl_->viewport_texture_lease, {});
}

void UiSceneHost::pre_render_writes_ex(
    std::string_view panel_id,
    const std::vector<caliper_ui::UiStateWrite>& state_writes,
    const std::vector<caliper_ui::UiPickWrite>& pick_writes,
    const std::vector<caliper_ui::UiHoverWrite>& hover_writes,
    const std::vector<caliper_ui::UiCursorWrite>& cursor_writes) {
    if (impl_->pre_render_writes_ex_hook) {
        impl_->pre_render_writes_ex_hook(
            std::string(panel_id), state_writes, pick_writes, hover_writes, cursor_writes);
    } else {
        std::optional<caliper_ui::UiPickWrite> last_pick;
        if (!pick_writes.empty())
            last_pick = pick_writes.back();
        pre_render_writes(panel_id, state_writes, last_pick, cursor_writes);
    }
}

caliper_ui::UiSceneInput UiSceneHost::finish_viewport(ImDrawList* dl) {
    caliper_ui::UiSceneInput out;
    if (!impl_->active.open || !impl_->active.entry)
        return out;

    Impl::ViewportEntry& vp = *impl_->active.entry;
    SceneView* view = impl_->active_view();
    if (view && impl_->piece && impl_->active.borrowed)
        impl_->bind_view(*view);
    const ImVec2 p0 = impl_->active.rmin;
    const ImVec2 p1 = impl_->active.rmax;
    const float rect_w = std::max(1.0f, p1.x - p0.x);
    const float rect_h = std::max(1.0f, p1.y - p0.y);
    const caliper_ui::UiCanvasInput canvas_inp = impl_->active.canvas_input;

    out.canvas = canvas_inp;
    bool used_gpu_pick = false;

    if (view) {
        if (!impl_->active.borrowed)
            vp.marks.clear_stale(*view);

        if (impl_->before_draw_hook)
            impl_->before_draw_hook();

        // Update program pointer prelude in physical pixels.
        const uint32_t pw = static_cast<uint32_t>(impl_->active.want_w);
        const uint32_t ph = static_cast<uint32_t>(impl_->active.want_h);
        const std::uint32_t buttons =
            (canvas_inp.down.left ? 1u : 0u) |
            (canvas_inp.down.right ? 2u : 0u) |
            (canvas_inp.down.middle ? 4u : 0u);
        view->set_pointer(
            canvas_inp.x * static_cast<float>(pw) / rect_w,
            canvas_inp.y * static_cast<float>(ph) / rect_h,
            canvas_inp.hovered ? buttons : 0u,
            canvas_inp.hovered);

#if defined(CALIPER_HAVE_DRAW)
        ensure_key_masks();
        if (key_masks() && &view->backend() == impl_->gfx) {
            const auto runtimes = view->draw_runtimes();
            used_gpu_pick = !vp.marks.parts().empty() || std::any_of(runtimes.begin(), runtimes.end(),
                [](const auto* runtime) { return runtime->uses_key_mask(); });
            const auto numeric = [](const caliper_ui::UiPickKey& key) {
                const auto value = key.as_int();
                return value && *value >= 0 && *value < caliper_pick::kMaskKeysMax;
            };
            for (const auto& [key, part] : vp.marks.parts())
                if ((part.single_key && !numeric(*part.single_key)) ||
                    std::any_of(part.keys.begin(), part.keys.end(), [&](const auto& k) { return !numeric(k); }))
                    used_gpu_pick = false;
            impl_->mask_state.poll();
            std::map<std::pair<std::string, int>, SceneView::PickBinding> bindings;
            for (const auto& [key, part] : vp.marks.parts()) {
                SceneView::PickBinding binding;
                binding.space = part.key_space;
                binding.highlight = part.auto_highlight;
                binding.selectable = part.selectable;
                const auto count = part.is_lines ? (part.strip ? (part.count ? part.count - 1 : 0) : part.count / 2) : part.count;
                if (!part.keys.empty() || part.single_key || part.is_lines) {
                    binding.keys.reserve(count);
                    for (std::size_t i = 0; i < count; ++i) {
                        const auto row = part.is_lines && !part.is_segment_keyed() && !part.strip ? 2 * i : i;
                        const auto value = part.key_for(row).as_int();
                        binding.keys.push_back(value && *value >= 0 && *value < caliper_pick::kMaskKeysMax
                            ? std::uint32_t(*value) : caliper_pick::kNoKey);
                        if (part.is_lines && !part.is_segment_keyed() && !part.single_key) {
                            const auto end = part.key_for(row + 1).as_int();
                            binding.secondary_keys.push_back(end && *end >= 0 && *end < caliper_pick::kMaskKeysMax
                                ? std::uint32_t(*end) : caliper_pick::kNoKey);
                        }
                    }
                }
                bindings.emplace(std::make_pair(key.path, int(part.is_lines ? caliper_scene::Primitive::Lines : caliper_scene::Primitive::Points)), std::move(binding));
            }
            view->set_key_masks(used_gpu_pick ? key_masks() : nullptr);
            view->set_pick_bindings(std::move(bindings), impl_->active.opts.key_space,
                sternbild::col::focus,
                impl_->active.look.accent ? impl_->active.look.accent : sternbild::col::bronze);
            std::uint32_t kind = 0;
            std::array<float, 4> bounds{};
            std::vector<std::array<float, 2>> polygon;
            std::string space;
            std::uint64_t seq = 0;
            if (vp.last_region_gesture) {
                const auto& gesture = *vp.last_region_gesture;
                kind = gesture.kind == caliper_ui::UiRegionGestureKind::Brush ? 1 :
                       gesture.kind == caliper_ui::UiRegionGestureKind::Lasso ? 2 :
                       gesture.kind == caliper_ui::UiRegionGestureKind::Clear ? 3 : 0;
                const float sx = float(pw) / rect_w, sy = float(ph) / rect_h;
                bounds = {gesture.x0 * sx, gesture.y0 * sy, gesture.x1 * sx, gesture.y1 * sy};
                for (const auto& point : gesture.vertices) polygon.push_back({point.first * sx, point.second * sy});
                space = gesture.space.value_or("");
                seq = gesture.seq;
            }
            view->set_gpu_pick_input(canvas_inp.hovered && !vp.gesture_captured_this_frame,
                canvas_inp.clicked.left && !vp.gesture_captured_this_frame, kind, bounds, std::move(polygon), std::move(space), seq);
        }
#endif
        const std::uint32_t clear =
            (impl_->active.look.deep ? impl_->active.look.deep : sternbild::col::deep) | 0xff000000u;
        const float scale = impl_->pixel_scale > 0.0f ? impl_->pixel_scale : 1.0f;
        std::string why;
        const auto uploads_before = view->resource_uploads();
        if (!view->render(pw, ph, scale, clear, &why) && !why.empty())
            view->note(why);
        impl_->panel_gpu_work |= view->resource_uploads() != uploads_before && view->backend().uploads_pending();

        impl_->viewport_texture_lease = view->retain_color_target();

#if defined(CALIPER_HAVE_DRAW)
        impl_->mask_state.flush([&] {
            // A later viewport can mutate a mask that an earlier viewport already drew.
            impl_->refresh_key_colors();
            view->refresh_key_colors();
        });
#endif
        const bool used_immediate_pick = !used_gpu_pick &&
            vp.picks.try_immediate_staged_pick(*view, impl_->pick_viewport(vp), canvas_inp);

        if (dl) {
            if (!draw_scene_image(*view, *dl, p0, p1)) {
                const ImU32 bg = impl_->active.look.deep ? impl_->active.look.deep : sternbild::col::deep;
                dl->AddRectFilled(p0, p1, bg);
            }
            if (!used_gpu_pick)
                impl_->draw_staged_key_highlights(
                    dl, vp, *view, p0, p1, impl_->active.look, vp.picks.hover(), vp.picks.click());
            draw_viewport_overlays(dl, *view, p0, p1, impl_->active.opts, impl_->active.look);
        }

        if (!used_immediate_pick && !vp.gesture_captured_this_frame)
            vp.picks.request_gpu_pick(*view, impl_->pick_viewport(vp), canvas_inp);

        vp.marks.release_sources();
        vp.picks.deliver(out, used_gpu_pick);
    } else if (dl) {
        const ImU32 bg = impl_->active.look.deep ? impl_->active.look.deep : sternbild::col::deep;
        const ImU32 rule = impl_->active.look.rule_faint ? impl_->active.look.rule_faint : sternbild::col::rule_faint;
        dl->AddRectFilled(p0, p1, bg);
        // Dear ImGui 1.92.8+ AddRect signature: (p_min, p_max, col, rounding, thickness, flags).
        dl->AddRect(p0, p1, rule, 0.0f, 1.0f, ImDrawFlags_None);
    }

    impl_->restore_borrowed_view();
    impl_->active.open = false;
    impl_->active.entry = nullptr;
    impl_->active.view = nullptr;
    return out;
}

void UiSceneHost::abort_viewport() {
    if (impl_->active.open && impl_->active.entry) {
        Impl::ViewportEntry& vp = *impl_->active.entry;
        vp.gesture_captured_this_frame = false;
        if (vp.last_region_gesture.has_value() && vp.last_region_gesture->active)
            vp.last_region_gesture.reset();
        vp.marks.release_sources();
    }
    impl_->next_suppress_left_drag = false;
    impl_->restore_borrowed_view();
    impl_->active.open = false;
    impl_->active.entry = nullptr;
    impl_->active.view = nullptr;
}

}  // namespace caliper_live_views
