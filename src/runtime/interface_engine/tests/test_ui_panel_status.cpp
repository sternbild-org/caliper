// Check which held stage the view returns to the panel.
#include "runtime/interface_engine/ui_panel_status.h"

#include <doctest/doctest.h>

#include <optional>

using caliper_ui::ui_other_step_stage;
using caliper_ui::UiFrameInput;

TEST_CASE("a frame at the newest available step can satisfy an older source cadence") {
    UiFrameInput input;
    input.cursor.live = false;
    input.cursor.step = 12;
    caliper::SourceGate gate;
    gate.ready = gate.total = 1;
    gate.step = 10;
    CHECK_FALSE(ui_other_step_stage(std::nullopt, input, gate, 12));
    CHECK_FALSE(ui_other_step_stage(12, input, gate, 12));
    CHECK_FALSE(ui_other_step_stage(10, input, gate, 12));
    gate.ready = 0;
    const auto stage = ui_other_step_stage(10, input, gate, 12);
    REQUIRE(stage);
    CHECK(stage->id == caliper::LoadStageId::sources);
    REQUIRE(stage->units);
    CHECK(stage->units->done == 0);
    CHECK(stage->units->total == 1);
}

TEST_CASE("a page cursor reports the held stage even when the panel title draws the mark") {
    UiFrameInput input;
    input.cursor.live = true;
    input.held_mark_in_chrome = true;
    caliper::SourceGate gate;
    CHECK_FALSE(ui_other_step_stage(5, input, gate, std::nullopt));
    input.page_cursor = input.cursor;
    const auto stage = ui_other_step_stage(5, input, gate, std::nullopt);
    REQUIRE(stage);
    CHECK(stage->id == caliper::LoadStageId::sources);
    CHECK(stage->label == "Receiving sources");
    CHECK_FALSE(stage->units);
}
