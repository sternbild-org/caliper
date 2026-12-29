// Point projection and hit tests use the depth range of the point renderer.
#include "runtime/live/live_point_pick.h"

#include "runtime/live/live_views_state.h"
#include "runtime/scene/camera.h"

#include <algorithm>
#include <cmath>

namespace caliper_live_views {
namespace {

constexpr uint64_t kHoverBudget = 1u << 18;

}  // namespace

// Nearest point to the cursor among those projected inside the image: a point
// whose drawn square covers the cursor wins (front-most first), else the one
// nearest in screen distance within `radius` px. Sampled above kHoverBudget.
Pick pick_point(const PointsPayload& points, const float mvp[16], ImVec2 p0, ImVec2 sz, ImVec2 m,
                float half_px, float att_ref, float radius, uint64_t* stride_out) {
    Pick best;
    const float* P = (const float*)points.pos_cpu;
    const uint64_t n = points.n;
    const uint64_t stride = n > kHoverBudget ? (n + kHoverBudget - 1) / kHoverBudget : 1;
    *stride_out = stride;
    int bucket = 2;                 // 0 covering, 1 near
    float key = 0.0f;
    for (uint64_t i = 0; i < n; i += stride) {
        const float x = P[3 * i], y = P[3 * i + 1], z = P[3 * i + 2];
        const float cw = mvp[3] * x + mvp[7] * y + mvp[11] * z + mvp[15];
        if (!(cw > 1e-9f)) continue;
        const float cx = mvp[0] * x + mvp[4] * y + mvp[8] * z + mvp[12];
        const float cy = mvp[1] * x + mvp[5] * y + mvp[9] * z + mvp[13];
        const float cz = mvp[2] * x + mvp[6] * y + mvp[10] * z + mvp[14];
        const float nz = cz / cw;
        if (!(nz >= 0.0f && nz <= 1.0f)) continue;
        const float sx = p0.x + (cx / cw * 0.5f + 0.5f) * sz.x;
        const float sy = p0.y + (0.5f - cy / cw * 0.5f) * sz.y;
        const float dx = sx - m.x, dy = sy - m.y;
        // With the depth cues a point is drawn larger or smaller by its distance.
        const float half = att_ref > 0.0f
            ? (half_px - 1.0f) * std::clamp(att_ref / cw, caliper_scene::kPointAttenMin, caliper_scene::kPointAttenMax) + 1.0f
            : half_px;
        if (std::fabs(dx) <= half && std::fabs(dy) <= half) {
            if (bucket > 0 || nz < key) { bucket = 0; key = nz; best = {(int64_t)i, sx, sy}; }
            continue;
        }
        if (bucket == 0) continue;
        const float d2 = dx * dx + dy * dy;
        if (d2 <= radius * radius && (bucket == 2 || d2 < key)) {
            bucket = 1;
            key = d2;
            best = {(int64_t)i, sx, sy};
        }
    }
    return best;
}

// Screen positions of the current sample under `mvp` (NaN: behind the camera
// or outside the depth range), as pick_point projects them.
void project_points(const PointsPayload& points, const float mvp[16], ImVec2 p0, ImVec2 sz, std::vector<float>* out) {
    const float* P = (const float*)points.pos_cpu;
    const uint64_t n = points.n;
    out->assign(2 * n, NAN);
    for (uint64_t i = 0; i < n; ++i) {
        const float x = P[3 * i], y = P[3 * i + 1], z = P[3 * i + 2];
        const float cw = mvp[3] * x + mvp[7] * y + mvp[11] * z + mvp[15];
        if (!(cw > 1e-9f)) continue;
        const float nz = (mvp[2] * x + mvp[6] * y + mvp[10] * z + mvp[14]) / cw;
        if (!(nz >= 0.0f && nz <= 1.0f)) continue;
        (*out)[2 * i] = p0.x + ((mvp[0] * x + mvp[4] * y + mvp[8] * z + mvp[12]) / cw * 0.5f + 0.5f) * sz.x;
        (*out)[2 * i + 1] = p0.y + (0.5f - (mvp[1] * x + mvp[5] * y + mvp[9] * z + mvp[13]) / cw * 0.5f) * sz.y;
    }
}

}  // namespace caliper_live_views
