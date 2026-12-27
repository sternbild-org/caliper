// The mask budget covers both host copies and readbacks since the start of a draw.
#include "runtime/interface_engine/ui_frame_guard.h"

#include <doctest/doctest.h>

TEST_CASE("the mask budget counts only readbacks from the current draw") {
    caliper_ui::UiFrameLimits limits;
    limits.max_pick_mask_bytes = 5;
    caliper_ui::UiFrameGuard guard(limits);
    guard.begin_frame(12);
    guard.consume_mask_bytes(nullptr, 2);
    guard.check_mask_bytes(15);
    CHECK_FALSE(guard.exceeded());
    guard.check_mask_bytes(16);
    CHECK(guard.exceeded());
    caliper_ui::UiFrameResult result;
    guard.report(result, 16, 0);
    CHECK(result.guard_usage.at("pick_mask_bytes").used == 6);

    guard.begin_frame(16);
    guard.report(result, 16, 0);
    CHECK_FALSE(guard.exceeded());
    CHECK(result.guard_usage.at("pick_mask_bytes").used == 0);
}
