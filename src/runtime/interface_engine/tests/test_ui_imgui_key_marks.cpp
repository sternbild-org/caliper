// Check the end of a mask transaction and the lifetime of the last picks.
#include "runtime/interface_engine/ui_imgui_key_marks.h"

#include <doctest/doctest.h>

TEST_CASE("a deferred key mask stays active until the frame takes it or cancels it") {
    caliper_ui::ImGuiKeyMarks marks(nullptr);
    marks.defer_commit();
    REQUIRE(marks.begin_key_mask_frame());
    marks.finish_key_mask_frame(true);
    CHECK(marks.release_key_mask_frame());
    CHECK_FALSE(marks.release_key_mask_frame());
    marks.defer_commit();
    REQUIRE(marks.begin_key_mask_frame());
    marks.finish_key_mask_frame(false);
    CHECK_FALSE(marks.release_key_mask_frame());
    REQUIRE(marks.begin_key_mask_frame());
    marks.finish_key_mask_frame(true);
    CHECK_FALSE(marks.release_key_mask_frame());
}

TEST_CASE("a piece takes its hover and click picks together only once") {
    caliper_ui::ImGuiKeyMarks marks(nullptr);
    caliper_ui::UiPickData pick;
    pick.index = 3;
    marks.hover(pick);
    pick.index = 7;
    marks.click(pick);
    const auto first = marks.consume_last_mark_pick();
    REQUIRE(first.hover_pick);
    REQUIRE(first.click_pick);
    CHECK(first.hover_pick->index == 3);
    CHECK(first.click_pick->index == 7);
    const auto next = marks.consume_last_mark_pick();
    CHECK_FALSE(next.hover_pick);
    CHECK_FALSE(next.click_pick);
}
