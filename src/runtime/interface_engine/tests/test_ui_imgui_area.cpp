// A child link read belongs to the child even when its parent publishes a link.
#include "runtime/interface_engine/ui_imgui_area.h"

#include "runtime/interface_engine/ui_imgui_internal.h"
#include "../../../../tests/support/interface_engine/imgui_frame.h"

#include <doctest/doctest.h>

#include <vector>

TEST_CASE("nested areas preserve the link reader and writer in the panel result") {
    using namespace caliper_ui;
    test::ImGuiFrame frame;
    const UiLookColors look;
    std::vector<UiWidgetRect> widgets;
    ImGuiUiBackend ui(look, ImGui::GetCursorScreenPos(), ImGui::GetWindowSize(), widgets);
    ui.area_begin("outer", 0, 0, 1, 1, {});
    ui.area_begin("inner", 0, 0, 1, 1, {});
    ui.area_link_read(UiLinkReadKind::state, "step");
    ui.area_end();
    ui.area_link_write();
    ui.area_end();

    const auto links = ui.finalize_areas();
    REQUIRE(links.size() == 2);
    CHECK(links[0].writes_links);
    CHECK(links[0].reads.empty());
    CHECK_FALSE(links[1].writes_links);
    CHECK(links[1].reads.count({UiLinkReadKind::state, "step"}) == 1);
}
