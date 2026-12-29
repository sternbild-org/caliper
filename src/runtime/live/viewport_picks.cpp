// Resolve entity and program hits and handle small batches of staged marks.
#include "runtime/live/viewport_picks.h"

#include "runtime/live/live_scene.h"
#include "runtime/live/staged_marks.h"
#include "runtime/live/viewport_projection.h"
#include "runtime/scene/camera.h"

#if defined(CALIPER_HAVE_DRAW)
#include "runtime/draw/draw_runtime.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>

namespace caliper_live_views {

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

}  // namespace caliper_live_views
