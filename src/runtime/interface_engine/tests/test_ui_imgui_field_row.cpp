// A field keeps its original label through a nested field and the end of the caller's string.
#include "runtime/interface_engine/ui_imgui_field_row.h"

#include "runtime/interface_engine/ui_imgui_internal.h"
#include "../../../../tests/support/interface_engine/imgui_frame.h"

#include <doctest/doctest.h>

#include <string>
#include <vector>

TEST_CASE("nested field rows retain the submitted labels until each row closes") {
    caliper_ui::test::ImGuiFrame frame;
    const caliper_ui::UiLookColors look;
    std::vector<caliper_ui::UiWidgetRect> widgets;
    caliper_ui::ImGuiUiBackend ui(look, {}, ImGui::GetIO().DisplaySize, widgets);
    std::string label = "Parent";
    ui.field_row_begin(label, "units");
    label = "Child";
    ui.field_row_begin(label, std::nullopt);
    label.clear();
    ui.dummy(1, 1);
    ui.field_row_end();
    ui.field_row_end();
    REQUIRE(widgets.size() == 2);
    CHECK(widgets.front().label == "Child");
    CHECK(widgets.back().label == "Parent");
}
