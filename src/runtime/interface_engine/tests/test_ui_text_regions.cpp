// Surface and window identifiers share one sequence. Only a scroll scope permits vertical clipping.
#include "runtime/interface_engine/ui_text_regions.h"

#include <doctest/doctest.h>

TEST_CASE("a surface has its own region and preserves the enclosing window") {
    caliper_ui::UiTextRegions regions;
    CHECK(regions.window().id == 0);
    regions.enter_window(false);
    CHECK(regions.window().id == 1);
    regions.begin_plot();
    regions.begin_canvas();
    regions.begin_scene();
    CHECK(regions.plot() == 2);
    CHECK(regions.canvas() == 3);
    CHECK(regions.scene() == 4);
    CHECK(regions.window().id == 1);
    regions.leave_window(false);
    CHECK(regions.window().id == 0);
}

TEST_CASE("vertical clip checks resume after the last scroll scope") {
    caliper_ui::UiTextRegions regions;
    regions.enter_scroll_table();
    CHECK_FALSE(regions.window().check_vertical_clip);
    regions.enter_window(true);
    regions.enter_window(false);
    regions.leave_window(false);
    regions.leave_scroll_table();
    CHECK_FALSE(regions.window().check_vertical_clip);
    regions.leave_window(true);
    CHECK(regions.window().check_vertical_clip);
    regions.leave_window(true);
    regions.leave_scroll_table();
    CHECK(regions.window().id == 0);
    CHECK(regions.window().check_vertical_clip);
}
