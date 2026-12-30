#include "app/pages/landing_project_form_view.h"

#include "app/pages/landing_screen.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("Cancel closes the project form without a request to create a project") {
    HeadlessLandingUi ui;
    LandingScreen screen;
    LandingScreen::Context ctx;
    bool create = false;
    ctx.new_project = [&](const auto&, const auto&, auto*) { create = true; return true; };
    auto draw = [&] { screen.draw(ctx); };
    ui.frame(draw);
    ui.frame(draw);
    float button[4];
    REQUIRE(screen.item_rect("empty:new-project", button));
    ui.click_center(button, draw);
    ui.frame(draw);
    REQUIRE(screen.item_rect("new-project:cancel", button));
    ui.click_center(button, draw);
    ui.frame(draw);
    CHECK_FALSE(screen.item_rect("new-project:name", button));
    CHECK_FALSE(create);
}
