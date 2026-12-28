// A cached point belongs to a single sample and camera. This frame-thread
// case checks when the view must read a new point index for the same cursor.
#include "runtime/live/live_points_panel.h"
#include "runtime/live/live_panel_store.h"

#include <doctest/doctest.h>

TEST_CASE("live points invalidate the cached source index on a sample or camera change") {
    caliper_live_views::View view("cloud", CALIPER_LIVE_KIND_POINTS);
    auto& panel = view.panel;
    REQUIRE(panel.needs_fit());
    panel.fit(view, 1.0f);
    CHECK_FALSE(panel.needs_fit());
    panel.cache_hover(1, 2, {12, 0, 0}, 3);
    REQUIRE_FALSE(panel.needs_hover(1, 2));
    CHECK(panel.hover().idx == 12);
    CHECK(panel.stride() == 3);
    panel.payload_changed();
    CHECK(panel.needs_hover(1, 2));
    panel.cache_hover(1, 2, {4, 0, 0}, 1);
    REQUIRE_FALSE(panel.needs_hover(1, 2));
    panel.request_fit();
    REQUIRE(panel.needs_fit());
    panel.fit(view, 1.0f);
    CHECK_FALSE(panel.needs_fit());
    CHECK(panel.needs_redraw());
    CHECK(panel.needs_hover(1, 2));
}
