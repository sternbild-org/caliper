// A disabled button must not submit an action.
#include "app/builder/builder_controls.h"

#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("A button accepts a click only while enabled" * doctest::test_suite("components")) {
    HeadlessLandingUi ui;
    caliper_host::BlueprintLook look;
    bool enabled = false, clicked = false;
    float rect[4]{};
    auto draw = [&] {
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("Controls");
        const auto pos = ImGui::GetCursorScreenPos();
        rect[0] = pos.x;
        rect[1] = pos.y;
        rect[2] = caliper_host::builder_controls::button_width(look, "Add");
        rect[3] = ImGui::GetFrameHeight();
        const ImRect bounds(pos, ImVec2(pos.x + rect[2], pos.y + rect[3]));
        clicked = caliper_host::builder_controls::button_at(look, "##add", bounds, "Add", enabled, false);
        ImGui::End();
    };
    ui.frame(draw);
    ui.click_center(rect, draw);
    CHECK_FALSE(clicked);
    enabled = true;
    ui.click_center(rect, draw);
    CHECK(clicked);
}
