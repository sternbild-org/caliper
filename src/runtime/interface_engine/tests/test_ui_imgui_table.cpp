// A rejected table must not take a scroll region from its parent.
#include "runtime/interface_engine/ui_imgui_table.h"

#include "runtime/interface_engine/ui_imgui_internal.h"
#include "../../../../tests/support/interface_engine/imgui_frame.h"

#include <doctest/doctest.h>

TEST_CASE("a rejected nested table leaves the parent scroll region active until close") {
    using namespace caliper_ui;
    test::ImGuiFrame frame;
    const UiLookColors look;
    UiPieceBody body;
    ImGuiFlow flow;
    UiTextRegions regions;
    ImGuiTables table;
    UiTableOptions opts;
    opts.scroll_y = true;
    REQUIRE(table.begin("outer", 1, opts, look, flow, body, regions));
    table.next_row();
    table.next_column();
    CHECK_FALSE(table.begin("invalid", 0, opts, look, flow, body, regions));
    CHECK(table.open());
    CHECK_FALSE(regions.window().check_vertical_clip);
    table.end(flow, body, regions);
    CHECK_FALSE(table.open());
    CHECK(regions.window().check_vertical_clip);
}
