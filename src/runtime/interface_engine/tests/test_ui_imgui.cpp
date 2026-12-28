// The next widget must leave the canvas clip before it draws.
#include "runtime/interface_engine/ui_imgui_internal.h"

#include "runtime/interface_engine/ui_pick_value.h"
#include "../../../../tests/support/interface_engine/imgui_frame.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <vector>

TEST_CASE("a widget closes the canvas and leaves its last mark for one read") {
    using namespace caliper_ui;
    test::ImGuiFrame frame;
    // ImGui uses the window bounds of the previous frame for hover.
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::End();
    ImGui::EndFrame();
    ImGui::GetIO().AddMousePosEvent(origin.x + 10, origin.y + 10);
    ImGui::NewFrame();
    ImGui::Begin("piece");

    const UiLookColors look;
    std::vector<UiWidgetRect> widgets;
    ImGuiUiBackend ui(look, {}, ImGui::GetIO().DisplaySize, widgets);
    REQUIRE(ui.canvas_begin("plot", 40, 24).hovered);
    REQUIRE(ui.active_surface_draw_list() != nullptr);
    ui.record_canvas_mark_hit_and_highlight(UiPickKey::from_int(7), "rows", false, true, true);
    ui.button("Next", 60, 24);
    CHECK(ui.active_surface_draw_list() == nullptr);
    CHECK(ui.canvas_finish().empty());
    REQUIRE(widgets.size() == 2);
    CHECK(widgets[0].label == "plot");
    CHECK(widgets[1].label == "Next");
    const auto pick = ui.consume_last_mark_pick();
    REQUIRE(pick.hover_pick.has_value());
    CHECK(pick.hover_pick->index == 7);
    CHECK(pick.hover_pick->space == "rows");
    CHECK_FALSE(ui.consume_last_mark_pick().hover_pick.has_value());
}
