// Point projection maps a sample to screen positions and finds the point under the cursor.
// Any thread can read the sample. A miss returns index -1, and clipped points project to NaN.
#pragma once

#include <imgui.h>

#include <cstdint>
#include <vector>

namespace caliper_live_views {

struct PointsPayload;

struct Pick {
    int64_t idx = -1;
    float sx = 0.0f, sy = 0.0f;
};

Pick pick_point(const PointsPayload& points, const float mvp[16], ImVec2 p0, ImVec2 sz, ImVec2 m,
                float half_px, float att_ref, float radius, uint64_t* stride_out);
void project_points(const PointsPayload& points, const float mvp[16], ImVec2 p0, ImVec2 sz, std::vector<float>* out);

}  // namespace caliper_live_views
