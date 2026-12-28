// A change of space can require a replay of the same commands with a different projection.
#include "runtime/interface_engine/ui_canvas_path.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_vm_args.h"

#include "lualib.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>

namespace caliper_ui {

std::pair<float, float> map_canvas_point(
    lua_State* state,
    UiBackend& backend,
    UiCoordSpace space,
    double x,
    double y,
    double z,
    const char* what) {
    if (space == UiCoordSpace::Pixels) {
        if (!is_finite_float_double(x) || !is_finite_float_double(y))
            luaL_error(state, "%s must be a finite number in 32-bit float range", what);
        return {static_cast<float>(x), static_cast<float>(y)};
    }
    std::pair<float, float> px{0.0f, 0.0f};
    if (space == UiCoordSpace::Plot) {
        px = backend.plot_to_local_pixels(x, y);
    } else {
        px = backend.scene_world_to_pixels(x, y, z);
    }
    if (!std::isfinite(px.first) || !std::isfinite(px.second))
        luaL_error(state, "%s projected to non-finite pixel coordinates", what);
    return px;
}

void UiCanvasPath::reset() {
    recorded_path.clear();
    recorded_path_has_open_subpath = false;
    path_has_geometry = false;
    path_materialized_space.reset();
    path_materialized_z = 0.0;
    path_explicit_space.reset();
    path_explicit_z = 0.0;
    path_has_bounds = false;
    path_min_x = path_max_x = path_min_y = path_max_y = 0.0f;
}

void UiCanvasPath::expand_path_bounds(float px, float py) {
    if (!path_has_bounds) {
        path_min_x = path_max_x = px;
        path_min_y = path_max_y = py;
        path_has_bounds = true;
    } else {
        if (px < path_min_x) path_min_x = px;
        if (px > path_max_x) path_max_x = px;
        if (py < path_min_y) path_min_y = py;
        if (py > path_max_y) path_max_y = py;
    }
}

std::optional<std::pair<float, float>> UiCanvasPath::center() const {
    if (!path_has_bounds)
        return std::nullopt;
    return std::pair{0.5f * (path_min_x + path_max_x), 0.5f * (path_min_y + path_max_y)};
}

bool UiCanvasPath::add(lua_State* state, UiBackend& backend, RecordedPathCmd cmd,
                       UiCoordSpace space, bool record, std::string* err) {
    cmd.space = space;
    if (record)
        append(cmd);
    return emit(state, backend, cmd, space, 0.0, &recorded_path_has_open_subpath, err);
}

bool UiCanvasPath::materialize(lua_State* state, UiBackend& backend, UiCoordSpace target_space,
                               std::optional<double> opt_z, bool explicit_projection, std::string* err) {
    const double target_z = opt_z.value_or(
        path_explicit_space.has_value() ? path_explicit_z : 0.0);
    const bool need_remat =
        path_has_geometry &&
        (!path_materialized_space.has_value() ||
         target_space != *path_materialized_space ||
         (target_space == UiCoordSpace::World && target_z != path_materialized_z));
    if (need_remat) {
        backend.canvas_begin_path();
        path_has_bounds = false;
        path_min_x = path_max_x = path_min_y = path_max_y = 0.0f;
        bool has_open_sub = false;
        for (const auto& cmd : recorded_path) {
            if (!emit(state, backend, cmd, target_space, target_z, &has_open_sub, err))
                return false;
        }
        path_materialized_space = target_space;
        path_materialized_z = target_z;
    }
    if (explicit_projection || opt_z.has_value()) {
        path_explicit_space = target_space;
        path_explicit_z = target_z;
    }
    return true;
}

void UiCanvasPath::append(RecordedPathCmd cmd) {
    if (cmd.kind != RecordedPathCmd::Kind::ClosePath) {
        if (!path_has_geometry) {
            path_has_geometry = true;
            path_materialized_space = cmd.space;
            path_materialized_z = 0.0;
        } else if (!path_materialized_space.has_value() ||
                   *path_materialized_space != cmd.space ||
                   (cmd.space == UiCoordSpace::World && path_materialized_z != 0.0)) {
            path_materialized_space.reset();
        }
    }
    recorded_path.push_back(cmd);
}

bool UiCanvasPath::emit(
    lua_State* state,
    UiBackend& backend,
    const RecordedPathCmd& cmd,
    UiCoordSpace space,
    double default_z,
    bool* has_open_subpath,
    std::string* err) {
    using Kind = RecordedPathCmd::Kind;
    switch (cmd.kind) {
        case Kind::MoveTo: {
            const auto [px, py] = map_canvas_point(
                state, backend, space, cmd.x0, cmd.y0, cmd.has_z0 ? cmd.z0 : default_z, "canvas move_to");
            expand_path_bounds(px, py);
            *has_open_subpath = true;
            return backend.canvas_move_to(px, py, err);
        }
        case Kind::LineTo: {
            const auto [px, py] = map_canvas_point(
                state, backend, space, cmd.x0, cmd.y0, cmd.has_z0 ? cmd.z0 : default_z, "canvas line_to");
            expand_path_bounds(px, py);
            *has_open_subpath = true;
            return backend.canvas_line_to(px, py, err);
        }
        case Kind::QuadTo: {
            const auto [pcx, pcy] = map_canvas_point(
                state, backend, space, cmd.x0, cmd.y0, cmd.has_z0 ? cmd.z0 : default_z, "canvas quad_to control");
            const auto [px, py] = map_canvas_point(
                state, backend, space, cmd.x1, cmd.y1, cmd.has_z1 ? cmd.z1 : default_z, "canvas quad_to end");
            expand_path_bounds(pcx, pcy);
            expand_path_bounds(px, py);
            *has_open_subpath = true;
            return backend.canvas_quad_to(pcx, pcy, px, py, err);
        }
        case Kind::CubicTo: {
            const auto [pc1x, pc1y] = map_canvas_point(
                state, backend, space, cmd.x0, cmd.y0, cmd.has_z0 ? cmd.z0 : default_z, "canvas cubic_to c1");
            const auto [pc2x, pc2y] = map_canvas_point(
                state, backend, space, cmd.x1, cmd.y1, cmd.has_z1 ? cmd.z1 : default_z, "canvas cubic_to c2");
            const auto [px, py] = map_canvas_point(
                state, backend, space, cmd.x2, cmd.y2, cmd.has_z2 ? cmd.z2 : default_z, "canvas cubic_to end");
            expand_path_bounds(pc1x, pc1y);
            expand_path_bounds(pc2x, pc2y);
            expand_path_bounds(px, py);
            *has_open_subpath = true;
            return backend.canvas_cubic_to(pc1x, pc1y, pc2x, pc2y, px, py, err);
        }
        case Kind::Arc:
            return emit_arc(
                state,
                backend,
                space,
                cmd.x0,
                cmd.y0,
                cmd.has_z0 ? cmd.z0 : default_z,
                cmd.x1,
                cmd.y1,
                cmd.z1,
                cmd.ccw,
                has_open_subpath,
                err);
        case Kind::ClosePath:
            backend.canvas_close_path();
            *has_open_subpath = false;
            return true;
    }
    return true;
}

bool UiCanvasPath::emit_arc(
    lua_State* state,
    UiBackend& backend,
    UiCoordSpace space,
    double cx,
    double cy,
    double z,
    double r,
    double a0,
    double a1,
    bool ccw,
    bool* has_open_subpath,
    std::string* err) {
    if (space == UiCoordSpace::Pixels) {
        if (!is_finite_float_double(cx) || !is_finite_float_double(cy) || !is_finite_float_double(r) ||
            !is_finite_float_double(a0) || !is_finite_float_double(a1)) {
            luaL_error(state, "canvas arc arguments must be finite numbers in 32-bit float range");
        }
        *has_open_subpath = true;
        const float fcx = static_cast<float>(cx);
        const float fcy = static_cast<float>(cy);
        const float fr = static_cast<float>(r);
        expand_path_bounds(fcx - fr, fcy - fr);
        expand_path_bounds(fcx + fr, fcy + fr);
        return backend.canvas_arc(
            fcx,
            fcy,
            fr,
            static_cast<float>(a0),
            static_cast<float>(a1),
            ccw,
            err);
    }

    constexpr double kTwoPiD = 6.28318530717958647692;
    if (r == 0.0) {
        const auto [px, py] = map_canvas_point(state, backend, space, cx, cy, z, "canvas arc center");
        expand_path_bounds(px, py);
        const bool ok = *has_open_subpath
            ? backend.canvas_line_to(px, py, err)
            : backend.canvas_move_to(px, py, err);
        *has_open_subpath = true;
        return ok;
    }

    double delta_d = a1 - a0;
    if (!std::isfinite(delta_d)) {
        if (err) *err = "vector arc angle delta must be finite";
        return false;
    }
    if (std::fabs(delta_d) >= kTwoPiD) {
        delta_d = ccw ? -kTwoPiD : kTwoPiD;
    } else if (!ccw) {
        if (delta_d < 0.0) {
            delta_d = std::fmod(delta_d, kTwoPiD);
            if (delta_d <= 0.0)
                delta_d += kTwoPiD;
        }
    } else {
        if (delta_d > 0.0) {
            delta_d = std::fmod(delta_d, kTwoPiD);
            if (delta_d >= 0.0)
                delta_d -= kTwoPiD;
        }
    }
    const double a0_mod = std::fmod(a0, kTwoPiD);
    const auto [pcx, pcy] = map_canvas_point(state, backend, space, cx, cy, z, "canvas arc center");
    const auto [pxr, pyr] = map_canvas_point(state, backend, space, cx + r, cy, z, "canvas arc rx");
    const auto [pxu, pyu] = map_canvas_point(state, backend, space, cx, cy + r, z, "canvas arc ry");
    const double px_r = std::max(
        std::hypot(static_cast<double>(pxr - pcx), static_cast<double>(pyr - pcy)),
        std::hypot(static_cast<double>(pxu - pcx), static_cast<double>(pyu - pcy)));
    const double abs_sweep = std::fabs(delta_d);
    int steps = 0;
    if (abs_sweep > 0.0) {
        const double est = std::ceil(abs_sweep * std::max(8.0, std::sqrt(std::max(1.0, px_r)) * 2.5) / kTwoPiD);
        steps = static_cast<int>(std::clamp(est, 4.0, 256.0));
    }

    const auto [fx, fy] = map_canvas_point(
        state, backend, space, cx + r * std::cos(a0_mod), cy + r * std::sin(a0_mod), z, "canvas arc start");
    expand_path_bounds(fx, fy);
    const bool first_ok = *has_open_subpath
        ? backend.canvas_line_to(fx, fy, err)
        : backend.canvas_move_to(fx, fy, err);
    if (!first_ok)
        return false;
    *has_open_subpath = true;

    for (int i = 1; i <= steps; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(steps);
        const double ang = a0_mod + delta_d * t;
        const auto [sx, sy] = map_canvas_point(
            state, backend, space, cx + r * std::cos(ang), cy + r * std::sin(ang), z, "canvas arc point");
        expand_path_bounds(sx, sy);
        if (!backend.canvas_line_to(sx, sy, err))
            return false;
    }
    return true;
}

}  // namespace caliper_ui
