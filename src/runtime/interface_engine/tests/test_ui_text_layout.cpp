// Check the report for separate regions and repeated labels.
#include "runtime/interface_engine/ui_text_layout.h"

#include <doctest/doctest.h>

#include <string>
#include <vector>

TEST_CASE("text overlap reports keep labels unique and compare only one region at a time") {
    caliper_ui::UiTextLayout layout;
    const auto record = [&](const char* label, int region) {
        layout.record(label, 10, 10, 80, 30, {0, 0}, {100, 100}, region, true, false);
    };
    record("Time", 1);
    record("Time", 1);
    record("Step", 2);
    record("  Mean  loss ", 1);
    std::vector<std::string> clipped, overlaps;
    layout.analyze(clipped, overlaps);
    CHECK(clipped.empty());
    REQUIRE(overlaps.size() == 1);
    CHECK(overlaps.front() == "\"Time\" overlaps \"Mean loss\"");
}

TEST_CASE("a scroll region ignores vertical clipping and still reports the right edge") {
    caliper_ui::UiTextLayout layout;
    layout.record("Loss", 0, -30, 100, 40, {0, 0}, {80, 50}, 1, false, false);
    std::vector<std::string> clipped, overlaps;
    layout.analyze(clipped, overlaps);
    REQUIRE(clipped.size() == 1);
    CHECK(clipped.front() == "\"Loss\" extends 20.0 px past right edge");
    CHECK(overlaps.empty());
}
