#include "app/pages/landing_run_preview.h"

#include "app/pages/landing_screen.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("The recent run preview reopens the workspace once per press") {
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
    ui.frame(draw);   // The preview alone must not request a workspace.
    CHECK(reopened == 0);
    ui.press("home:reopen-run", draw);
    REQUIRE(reopened == 1);
    ui.frame(draw);   // A draw without input must not dispatch the request again.
    CHECK(reopened == 1);
}
