// Exercise the installed row and its inspector without a native window.
#include "app/pages/landing_instruments_view.h"

#include "app/pages/landing_screen.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "runtime/ui/control_press.h"
#include "recent_support.h"
#include "../../../../tests/support/blueprint_instrument_fixture.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

#include <vector>

TEST_CASE("The Instruments inspector launches the ready row and clears its actions when the list empties") {
    TempDir workspace("instruments");
    // A saved demo appears in Instruments. Other workspace blueprints stay in the project.
    caliper_test::write_blueprint_instrument(workspace.path / "instruments" / "scope", "scope",
                                            "local.scope", "1.0.0", caliper_test::kValidBlueprint,
                                            "tag = \"Demo\"\n");
    caliper_host::InstrumentLoader loader({}, workspace.str("data"));
    loader.set_workspace(workspace.path.string());
    REQUIRE(loader.rescan_workspace() == 1);
    // The view needs a ready row even in builds without the blueprint runtime.
    loader.at(0).status = caliper_host::InstrumentStatus::Ready;
    const LandingScreen::SavedRows saved{{"scope", {"scope", "Scope"}}};

    HeadlessLandingUi ui;
    LandingScreen screen;
    LandingScreen::Context ctx;
    ctx.loader = &loader;
    ctx.saved = &saved;
    ctx.file_action = [](auto, const auto&) {};
    std::vector<int> launches;
    ctx.launch = [&](int index) { launches.push_back(index); };
    screen.show_section(LandingScreen::Section::instruments);
    auto draw = [&] { screen.draw(ctx); };
    ui.frame(draw);
    CHECK(screen.row_status_text("scope") == "READY");
    float button[4];
    REQUIRE(screen.item_rect("inspector:primary", button));
    CHECK(button[2] > 0);
    CHECK(button[3] > 0);
    CHECK(screen.item_rect("instrument-actions", button));
    CHECK(launches.empty());

    caliper_ui::ControlPress press;
    press.offer("inspector:primary");
    ui.frame(draw);
    CHECK(press.finish());
    CHECK(launches == std::vector<int>{0});

    ctx.loader = nullptr;
    ui.frame(draw);
    CHECK_FALSE(screen.item_rect("inspector:primary", button));
    CHECK_FALSE(screen.item_rect("instrument-actions", button));
    CHECK(screen.selected_index() == -1);
}
