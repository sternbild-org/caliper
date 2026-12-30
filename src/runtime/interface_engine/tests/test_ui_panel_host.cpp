// A new host selection must replace any prior piece or review status.
#include "runtime/interface_engine/ui_panel_host.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("a panel host clears the review when it reloads the same piece") {
    using namespace caliper_ui;
    HeadlessLandingUi surface;
    UiPanelHost host;
    const auto load = [&] {
        host.set_piece("sample", "sample", R"luau(
return { draw = function(_ctx: UiContext)
    ui.button("Sample")
end }
)luau");
    };
    load();
    REQUIRE(host.compiled().value_or(false));
    UiForeignReviewInfo info;
    info.program_id = "sample";
    host.set_foreign_review(info);
    CHECK_FALSE(host.compiled().has_value());
    CHECK_FALSE(host.has_ready_live_frame());

    load();
    REQUIRE(host.compiled().value_or(false));
    UiPanelDrawOutput out;
    surface.frame([&] {
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("Page");
        out = host.draw({80, 100}, {590, 440}, {}, {});
        ImGui::End();
    });
    REQUIRE_MESSAGE(out.error.ok(), out.error.message);
    CHECK_FALSE(out.error_card);
    CHECK_FALSE(out.foreign_approved);
    REQUIRE(out.widgets.size() == 1);
    CHECK(out.widgets.front().label == "Sample");
}
