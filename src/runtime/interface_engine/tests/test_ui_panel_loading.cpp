// Check the stage clock and progress between frames of the same panel.
#include "runtime/interface_engine/ui_panel_loading.h"

#include <doctest/doctest.h>

using caliper::LoadStageId;
using caliper_ui::UiPanelLoading;

TEST_CASE("a new stage restarts the clock and keeps the progress of consecutive frames") {
    UiPanelLoading loading(-1, -1, 0, 0);
    CHECK(loading.advance(1, LoadStageId::model, 10, 0.5));
    CHECK_FALSE(loading.advance(2, LoadStageId::model, 12, 0.25));
    CHECK(loading.since() == 10);
    CHECK(loading.advance(3, LoadStageId::data, 15, 0.25));
    CHECK(loading.since() == 15);
    CHECK(loading.fill() == 0.5f);
    CHECK(loading.last_frame() == 3);
    CHECK(loading.stage_id() == static_cast<int>(LoadStageId::data));
}

TEST_CASE("a gap starts a new progress interval and unknown progress clears the fill") {
    UiPanelLoading loading(4, static_cast<int>(LoadStageId::data), 12, 0.75f);
    CHECK(loading.advance(6, LoadStageId::data, 20, 0.25));
    CHECK(loading.since() == 20);
    CHECK(loading.fill() == 0.25f);
    CHECK_FALSE(loading.advance(7, LoadStageId::data, 21, std::nullopt));
    CHECK(loading.fill() == 0);
}
