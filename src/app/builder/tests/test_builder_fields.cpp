// A field follows the supplied value until it receives focus.
#include "app/builder/builder_fields.h"

#include "runtime/ui/control_press.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("The active field keeps its edit across frames" * doctest::test_suite("components")) {
    HeadlessLandingUi ui;
    caliper_host::BlueprintLook look;
    caliper_host::BuilderFields fields;
    caliper_host::Field field;
    std::string current = "first";
    auto draw = [&] {
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("Fields");
        const auto pos = ImGui::GetCursorScreenPos();
        const ImRect bounds(pos, ImVec2(pos.x + ImGui::GetContentRegionAvail().x, pos.y + ImGui::GetFrameHeight()));
        field = fields.text_field(look, "title", "##title", bounds, current, "", false);
        ImGui::End();
    };
    ui.frame(draw);
    CHECK(field.value == current);
    current.clear();
    caliper_ui::ControlPress press;
    press.offer("title");
    ui.frame(draw);
    REQUIRE(press.finish());
    REQUIRE(field.active);
    ui.type("draft", draw);
    REQUIRE(field.changed);
    current = "new";
    ui.frame(draw);
    CHECK(field.value == "draft");
}
