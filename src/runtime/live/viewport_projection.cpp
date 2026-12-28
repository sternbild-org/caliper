// Direct reads and a live piece use the same projection rules.
#include "runtime/live/viewport_projection.h"

#include "runtime/live/live_scene.h"
#include "runtime/scene/camera.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <tuple>
#include <utility>
#include <variant>

namespace caliper_live_views {
namespace {

caliper_scene::Aabb default_orbit_bounds() {
    caliper_scene::Aabb b;
    b.lo[0] = b.lo[1] = b.lo[2] = -1.0;
    b.hi[0] = b.hi[1] = b.hi[2] = 1.0;
    b.valid = true;
    return b;
}

}  // namespace

ViewportProjection::ViewportProjection(
    const SceneView& view, bool has_pan_zoom_program, ImVec2 rmin, ImVec2 rmax, int fb_w, int fb_h)
    : w(std::max(1.0, static_cast<double>(rmax.x - rmin.x))),
      h(std::max(1.0, static_cast<double>(rmax.y - rmin.y))),
      cam(view.effective_camera()),
      valid(compute_viewport_clip(view, cam, has_pan_zoom_program, rmin, rmax, fb_w, fb_h, &clip, &eff_aspect)) {}

std::pair<float, float> ViewportProjection::world_to_pixels(double x, double y, double z) const {
    if (!valid)
        return {static_cast<float>(w * 0.5), static_cast<float>(h * 0.5)};
    double hp[4] = {};
    caliper_scene::transform_h(clip, {x, y, z}, hp);
    if (!std::isfinite(hp[3]) || std::fabs(hp[3]) < 1e-12)
        return {static_cast<float>(w * 0.5), static_cast<float>(h * 0.5)};
    const double nx = hp[0] / hp[3];
    const double ny = hp[1] / hp[3];
    const float px = static_cast<float>((nx + 1.0) * 0.5 * w);
    const float py = static_cast<float>((1.0 - ny) * 0.5 * h);
    return {px, py};
}

std::tuple<double, double, double> ViewportProjection::pixels_to_world(float px, float py, double z) const {
    if (!valid)
        return {0.0, 0.0, z};
    const double nx = (static_cast<double>(px) / w) * 2.0 - 1.0;
    const double ny = 1.0 - (static_cast<double>(py) / h) * 2.0;

    if (const auto* pz = std::get_if<caliper_scene::PanZoom>(&cam)) {
        const double half_w = pz->half_height * eff_aspect;
        const double wx = pz->center[0] + nx * half_w;
        const double wy = pz->y_down
            ? (pz->center[1] - ny * pz->half_height)
            : (pz->center[1] + ny * pz->half_height);
        return {wx, wy, z};
    }

    caliper_scene::Mat4 inv;
    if (!caliper_scene::inverse(clip, &inv))
        return {0.0, 0.0, z};

    auto unproject_ndc = [&](double ndc_z) -> std::optional<caliper_scene::Vec3> {
        double p[4] = {};
        for (int r = 0; r < 4; ++r) {
            p[r] = inv.at(r, 0) * nx + inv.at(r, 1) * ny + inv.at(r, 2) * ndc_z + inv.at(r, 3);
        }
        if (!std::isfinite(p[3]) || std::fabs(p[3]) < 1e-12)
            return std::nullopt;
        return caliper_scene::Vec3{p[0] / p[3], p[1] / p[3], p[2] / p[3]};
    };

    const auto p0 = unproject_ndc(0.0);
    const auto p1 = unproject_ndc(1.0);
    if (!p0 || !p1)
        return {0.0, 0.0, z};
    const caliper_scene::Vec3 d{p1->x - p0->x, p1->y - p0->y, p1->z - p0->z};
    if (std::fabs(d.z) > 1e-9) {
        const double t = (z - p0->z) / d.z;
        return {p0->x + t * d.x, p0->y + t * d.y, z};
    }
    // Ray nearly parallel to plane world.z == z: project orbit target onto ray.
    caliper_scene::Vec3 tgt{0.0, 0.0, z};
    if (const auto* o = std::get_if<caliper_scene::Orbit>(&cam))
        tgt = {o->target[0], o->target[1], o->target[2]};
    const double dd = d.x * d.x + d.y * d.y + d.z * d.z;
    if (dd > 1e-12) {
        const double t = ((tgt.x - p0->x) * d.x + (tgt.y - p0->y) * d.y + (tgt.z - p0->z) * d.z) / dd;
        return {p0->x + t * d.x, p0->y + t * d.y, p0->z + t * d.z};
    }
    return {p0->x, p0->y, z};
}

bool compute_viewport_clip(
    const SceneView& view,
    const caliper_scene::ViewCamera& cam,
    bool has_pan_zoom_program,
    ImVec2 rmin,
    ImVec2 rmax,
    int fb_w,
    int fb_h,
    caliper_scene::Mat4* out_clip,
    double* out_panzoom_aspect) {
    const double w = std::max(1.0, static_cast<double>(rmax.x - rmin.x));
    const double h = std::max(1.0, static_cast<double>(rmax.y - rmin.y));
    const double aspect = w / h;

    if (const auto* pz = std::get_if<caliper_scene::PanZoom>(&cam)) {
        const bool normalized =
            !view.tree().scene_bounds().valid &&
            (view.normalized_program_camera() || has_pan_zoom_program);
        const double eff_aspect = normalized ? 1.0 : aspect;
        if (out_panzoom_aspect)
            *out_panzoom_aspect = eff_aspect;
        if (out_clip)
            *out_clip = caliper_scene::panzoom_projection(*pz, eff_aspect);
        return true;
    }

    if (out_panzoom_aspect)
        *out_panzoom_aspect = aspect;

    const uint32_t pw = static_cast<uint32_t>(std::max(1, view.width() ? int(view.width()) : fb_w));
    const uint32_t ph = static_cast<uint32_t>(std::max(1, view.height() ? int(view.height()) : fb_h));
    caliper_scene::CameraMatrices cm = caliper_scene::camera_matrices(cam, view.tree(), pw, ph);
    if (!cm.ok) {
        if (const auto* o = std::get_if<caliper_scene::Orbit>(&cam)) {
            cm.view = caliper_scene::orbit_view(*o);
            cm.proj = caliper_scene::orbit_projection(*o, default_orbit_bounds(), aspect);
            cm.ok = true;
        }
    }
    if (!cm.ok)
        return false;
    if (out_clip)
        *out_clip = cm.proj * cm.view;
    return true;
}

}  // namespace caliper_live_views
