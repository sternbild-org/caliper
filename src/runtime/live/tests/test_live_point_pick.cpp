// The front point wins at a shared screen position. The depth test rejects a third point.
#include "runtime/live/live_point_pick.h"

#include "runtime/live/live_views_state.h"

#include <doctest/doctest.h>

#include <cmath>

namespace caliper_live_views {

TEST_CASE("point projection and pick use the same depth range") {
    const float positions[] = {0.5f, 0.5f, 0.75f, 0.5f, 0.5f, 0.25f, 0.5f, 0.5f, -1.0f};
    PointsPayload points;
    points.pos_cpu = reinterpret_cast<const uint8_t*>(positions);
    points.n = 3;
    const float mvp[] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const ImVec2 origin(5, 10), size(100, 80);
    std::vector<float> screen;
    project_points(points, mvp, origin, size, &screen);
    REQUIRE(screen.size() == 6);
    CHECK(screen[2] == 80);
    CHECK(screen[3] == 30);
    CHECK(std::isnan(screen[4]));
    CHECK(std::isnan(screen[5]));
    uint64_t stride = 0;
    const auto hit = pick_point(points, mvp, origin, size, ImVec2(80, 30), 1, 0, 8, &stride);
    CHECK(hit.idx == 1);
    CHECK(hit.sx == screen[2]);
    CHECK(hit.sy == screen[3]);
    CHECK(stride == 1);
}

}  // namespace caliper_live_views
