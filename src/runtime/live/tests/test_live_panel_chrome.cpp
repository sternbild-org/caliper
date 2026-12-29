// A replacement has no data coordinates until it draws its own payload.
#include "runtime/live/live_panel_chrome.h"

#include "runtime/embed/embed_core.h"

#include <doctest/doctest.h>

namespace caliper_live_views {

TEST_CASE("a replacement panel does not inherit the previous data window") {
    PanelChrome previous;
    previous.report({2, 3}, {4, 5}, {6, 10, 7, 12}, true);
    REQUIRE(previous.geo_valid);

    PanelChrome replacement;
    replacement.inherit_placement(previous);
    CHECK_FALSE(replacement.geo_valid);
    replacement.report_scene({2, 3}, {4, 5}, "camera");
    REQUIRE(replacement.geo_valid);
    CHECK(replacement.geo_text == "camera");
    CHECK_FALSE(replacement.geo_ydown);
    CHECK(replacement.geo_window[0] == 0.0);
    CHECK(previous.geo_window[0] == 6.0);
}

TEST_CASE("a new row of panels wraps within its work area") {
    CaliperCore core;
    core.canvas_w = 800;
    core.canvas_h = 600;
    core.scale = 2.0f;
    core.area_x = 40.0f;
    core.area_y = 20.0f;
    const ImVec2 first = core.tiles.next(core, 260, 180);
    const ImVec2 next = core.tiles.next(core, 210, 90);
    CHECK(next.x == first.x);
    CHECK(next.y == first.y + 180 + 8);  // The height of the first panel and the gap between rows.
    const ImVec2 restart = core.tiles.next(core, 210, 90);
    CHECK(restart.x == first.x);
    CHECK(restart.y == first.y);
}

}  // namespace caliper_live_views
