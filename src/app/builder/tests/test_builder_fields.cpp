// A field follows the supplied value until it receives focus.
#include "app/builder/builder_fields.h"

#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("The active field keeps its edit across frames" * doctest::test_suite("components")) {
    HeadlessLandingUi ui;
    caliper_host::BlueprintLook look;
    caliper_host::BuilderFields fields;
    caliper_host::Field field;
    std::string current = "first";
    float rect[4]{};
    auto draw = [&] {
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("Fields");
        const auto pos = ImGui::GetCursorScreenPos();
        rect[0] = pos.x;
        rect[1] = pos.y;
        rect[2] = ImGui::GetContentRegionAvail().x;
        rect[3] = ImGui::GetFrameHeight();
        const ImRect bounds(pos, ImVec2(pos.x + rect[2], pos.y + rect[3]));
        field = fields.text_field(look, "title", "##title", bounds, current, "", false);
        ImGui::End();
    };
    ui.frame(draw);
    CHECK(field.value == current);
    current.clear();
    ui.click_center(rect, draw);
    REQUIRE(field.active);
    ui.type("draft", draw);
    REQUIRE(field.changed);
    current = "new";
    ui.frame(draw);
    CHECK(field.value == "draft");
}
