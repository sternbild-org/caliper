#include "app/pages/landing_projects_view.h"

#include "app/pages/landing_screen.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("The empty Projects view opens the new project form from its own row") {
    HeadlessLandingUi ui;
    LandingScreen screen;
    LandingScreen::Context ctx;
    auto draw = [&] { screen.draw(ctx); };
    ui.frame(draw);
    ui.frame(draw);
    float button[4];
    REQUIRE(screen.item_rect("empty:new-project", button));
    ui.click_center(button, draw);
    ui.frame(draw);
    float field[4];
    REQUIRE(screen.item_rect("new-project:name", field));
    CHECK(field[2] > 0);
}
