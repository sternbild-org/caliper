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
    ui.press("empty:new-project", draw);
    float button[4];
    REQUIRE(screen.item_rect("new-project:name", button));
    ui.press("new-project:cancel", draw);
    ui.frame(draw);   // The next draw omits the fields of a closed popup.
    CHECK_FALSE(screen.item_rect("new-project", button));
    CHECK_FALSE(screen.item_rect("new-project:name", button));
    CHECK_FALSE(create);
}
