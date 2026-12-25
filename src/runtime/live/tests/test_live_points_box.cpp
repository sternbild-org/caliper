// The box uses the producer bounds first and caches the sample bounds for one update.
#include "runtime/live/live_points_box.h"

#include "runtime/live/live_views_state.h"

#include <doctest/doctest.h>

#include <cmath>

namespace caliper_live_views {

TEST_CASE("a point update changes the box after the cache key changes") {
    float positions[] = {-2, 1, 0, 4, 3, 7, 20, NAN, 10};
    PointsPayload points;
    points.pos_cpu = reinterpret_cast<const uint8_t*>(positions);
    points.n = 3;
    PointsBox cache;
    float box[6];
    CHECK_FALSE(cache.bounds(nullptr, nullptr, 0, box));
    REQUIRE(cache.bounds(nullptr, &points, 1, box));
    CHECK(box[0] == -2);
    CHECK(box[1] == 4);
    CHECK(box[5] == 7);
    positions[3] = 9;
    const float producer[] = {0, 12, 0, 12, 0, 12};
    REQUIRE(cache.bounds(producer, nullptr, 1, box));
    CHECK(box[1] == 12);
    REQUIRE(cache.bounds(nullptr, &points, 1, box));
    CHECK(box[1] == 4);
    REQUIRE(cache.bounds(nullptr, &points, 2, box));
    CHECK(box[1] == 9);
}

}  // namespace caliper_live_views
