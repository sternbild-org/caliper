// A linked placement changes the count when the new picture becomes visible.
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_panel_host.h"
#include "runtime/interface_engine/ui_live.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("a linked placement records the frame count only after promotion") {
    using namespace caliper_ui;
    HeadlessLandingUi surface;
    UiPanelHost host{UiPanelHost::Mode::Live};
    host.set_piece("sample", "sample", R"luau(
return { draw = function(_ctx: UiContext)
    ui.button("Sample")
end }
)luau");
    UiFrameInput input;
    input.panel_id = "main";
    input.source_revision = 1;
    UiPanelDrawOutput out;
    bool group_ready = false;
    do {
        ++input.frame;
        surface.frame([&] {
            ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
            ImGui::Begin("Page");
            UiLivePanel::Placement placement;
            out = UiLivePanel::draw_linked(host, {80, 100}, {590, 440}, input, {}, placement);
            // The group holds the first picture until every panel is ready.
            placement.stage(group_ready ? input.source_revision : placement.current);
            CHECK(host.frames_drawn() == 0);
            placement.commit(out, input);
            if (!group_ready && placement.ready(input.source_revision)) {
                CHECK(out.loading);
                CHECK(out.input_changed);
                group_ready = true;
            }
            ImGui::End();
        });
        REQUIRE_MESSAGE(out.error.ok(), out.error.message);
    } while (!out.published);
    REQUIRE(out.frames == 1);
    CHECK(host.frames_drawn() == out.frames);
    REQUIRE(out.widgets.size() == 1);
    CHECK(out.widgets.front().label == "Sample");
}
