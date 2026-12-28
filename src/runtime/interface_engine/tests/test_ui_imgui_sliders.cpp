// A slider keeps a published edit until the page cursor changes.
#include "runtime/interface_engine/ui_imgui_sliders.h"

#include "runtime/interface_engine/ui_imgui_internal.h"
#include "../../../../tests/support/interface_engine/imgui_frame.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <vector>

TEST_CASE("a labeled slider returns its pending edit only for the published cursor") {
    caliper_ui::test::ImGuiFrame frame;
    const caliper_ui::UiLookColors look;
    std::vector<caliper_ui::UiWidgetRect> widgets;
    caliper_ui::ImGuiUiBackend ui(look, {}, ImGui::GetIO().DisplaySize, widgets);
    caliper_ui::UiSliderEdits edits;
    ui.slider_edits = &edits;
    ImGui::PushID("Step");
    const ImGuiID track = ImGui::GetID("##track");
    int value = 0;
    edits.draw_track(track, value, [&] { value = 7; return true; });
    ImGui::PopID();
    edits.publish();
    edits.next_frame(7);
    const auto pending = ui.slider_int("Step", 2, 0, 10);
    CHECK(pending.first == 7);
    CHECK_FALSE(pending.second);
    edits.next_frame(8);
    value = 8;
    edits.draw_track(track, value, [] { return false; });
    CHECK(value == 8);
}
