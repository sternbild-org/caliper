#include "app/pages/landing_instruments_view.h"

#include "app/pages/landing_screen.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("The empty Instruments view clears the demo inspector action") {
    HeadlessLandingUi ui;
    LandingScreen screen;
    LandingScreen::Context ctx;
    auto& entry = ctx.demos.emplace_back();
    entry.demo.id = "example";
    entry.demo.title = "Example";
    auto draw = [&] { screen.draw(ctx); };
    screen.show_section(LandingScreen::Section::demos);
    ui.frame(draw);
    ui.frame(draw);
    float button[4];
    REQUIRE(screen.item_rect("inspector:primary", button));
    screen.show_section(LandingScreen::Section::instruments);
    ui.frame(draw);
    CHECK_FALSE(screen.item_rect("inspector:primary", button));
    CHECK_FALSE(screen.item_rect("instrument-actions", button));
    CHECK(screen.selected_index() == -1);
}
