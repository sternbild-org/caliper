#include "app/pages/landing_run_preview.h"

#include "app/pages/landing_screen.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("The recent run preview reopens the workspace once per click") {
    HeadlessLandingUi ui;
    LandingScreen screen;
    LandingScreen::RunPreview run;
    run.workspace = "Project";
    run.state = "ended";
    LandingScreen::Context ctx;
    ctx.run_preview = &run;
    int reopened = 0;
    ctx.reopen_run_workspace = [&] { ++reopened; };
    auto draw = [&] { screen.draw(ctx); };
    ui.frame(draw);
    ui.frame(draw);
    float button[4];
    REQUIRE(screen.item_rect("home:reopen-run", button));
    CHECK(reopened == 0);
    ui.click_center(button, draw);
    ui.frame(draw);
    CHECK(reopened == 1);
}
