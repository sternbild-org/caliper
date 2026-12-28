// Panel links map source rows to a sample. Each case owns its frame-thread state.
#include "runtime/live/live_panel_link.h"

#include <doctest/doctest.h>

TEST_CASE("live panel links refresh point selection once per sample or link version") {
    caliper_live_views::PanelLink link;
    CHECK_FALSE(link.set("points", {8, 3, 3}));
    CHECK(link.items() == std::vector<int64_t>{3, 8});
    CHECK(link.refresh_points(7));
    CHECK_FALSE(link.refresh_points(7));
    CHECK(link.refresh_points(8));
    CHECK_FALSE(link.set("points", {4}));
    CHECK(link.refresh_points(8));
    CHECK(link.set("rows", {6}));
    CHECK_FALSE(link.refresh_points(9));
    CHECK_FALSE(link.intersects(3, 6));
    CHECK(link.intersects(6, 7));
}
