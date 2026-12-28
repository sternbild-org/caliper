// A nested area must not consume the next item of the parent flow.
#include "runtime/interface_engine/ui_imgui_flow.h"

#include "../../../../tests/support/interface_engine/imgui_frame.h"

#include <doctest/doctest.h>

#include <utility>

TEST_CASE("an area preserves the pending same line of its parent column") {
    caliper_ui::test::ImGuiFrame frame;
    caliper_ui::ImGuiFlow flow;
    flow.begin_group(false);
    flow.before_item();
    ImGui::TextUnformatted("value");
    flow.same_line(0, -1);
    auto parent = flow.enter_area();
    CHECK(flow.wraps_text(false));
    flow.begin_group(true);
    CHECK_FALSE(flow.wraps_text(false));
    flow.before_item();
    flow.end_group();
    flow.leave_area(std::move(parent));
    CHECK_FALSE(flow.wraps_text(false));
    flow.before_item();
    CHECK(flow.wraps_text(false));
    CHECK_FALSE(flow.wraps_text(true));
    flow.end_group();
}
