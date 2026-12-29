// Frame-thread range tests use local statistics and check the limits sent to the renderer.
#include "runtime/live/live_auto_range.h"
#include "compute/live/live_source.h"

#include <doctest/doctest.h>

#include <limits>

using caliper_live_views::AutoRange;

TEST_CASE("live auto range keeps finite limits across fixed and nonfinite snapshots") {
    AutoRange range;
    float stats[] = {4.0f, 4.0f};
    CaliperLiveSnapshot s{};
    s.flags = CALIPER_LIVE_APPLY_AUTO_VMIN | CALIPER_LIVE_APPLY_AUTO_VMAX;
    s.stats = stats;
    s.stats_count = 2;
    float lo, hi;
    std::string why;
    REQUIRE(range.resolve(s, &lo, &hi, &why));
    CHECK(lo == 3.5f);
    CHECK(hi == 4.5f);

    s.flags = 0;
    s.vmin = s.vmax = 9.0f;
    REQUIRE(range.resolve(s, &lo, &hi, &why));
    CHECK(lo == 8.5f);
    CHECK(hi == 9.5f);

    s.flags = CALIPER_LIVE_APPLY_AUTO_VMAX;
    stats[1] = std::numeric_limits<float>::quiet_NaN();
    REQUIRE(range.resolve(s, &lo, &hi, &why));
    CHECK(lo == 8.5f);
    CHECK(hi == 9.5f);
}

TEST_CASE("live auto range distinguishes absent source statistics from an invalid typed snapshot") {
    AutoRange range;
    float lo, hi;
    std::string why;
    CaliperLiveSnapshot typed{};
    typed.flags = CALIPER_LIVE_APPLY_AUTO_VMIN;
    CHECK_FALSE(range.resolve(typed, &lo, &hi, &why));

    caliper_live::Snapshot source;
    source.flags = CALIPER_LIVE_SNAP_AUTO_VMIN | CALIPER_LIVE_SNAP_AUTO_VMAX;
    range.resolve(source, &lo, &hi);
    CHECK(lo == -0.5f);
    CHECK(hi == 0.5f);
}
