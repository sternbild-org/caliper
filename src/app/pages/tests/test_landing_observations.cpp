// Check replacement within a frame and reset at the next frame.
#include "app/pages/landing_observations.h"

#include <doctest/doctest.h>

TEST_CASE("landing observations keep the last rectangle and clear all values at the next frame") {
    LandingObservations frame;
    frame.record("row", 1, 2, 3, 4);
    frame.record("row", 8, 9, 30, 40);
    frame.set_row_status("row", "Loading");
    frame.set_inspector_text("feature");
    float rect[4] = {};
    REQUIRE(frame.item_rect("row", rect));
    CHECK(rect[0] == 8);
    CHECK(rect[1] == 9);
    CHECK(rect[2] == 30);
    CHECK(rect[3] == 40);
    CHECK(frame.row_status_text("row") == "Loading");
    CHECK(frame.inspector_text() == "feature");

    frame.clear();
    CHECK_FALSE(frame.item_rect("row", rect));
    CHECK(frame.row_status_text("row").empty());
    CHECK(frame.inspector_text().empty());
}
