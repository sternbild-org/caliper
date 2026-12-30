// Check the order of the start screen callbacks in one frame.
#include "app/pages/landing_screen.h"

#include "runtime/ui/control_press.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("Landing dispatches Live once after the status bar, tray and section draw") {
    HeadlessLandingUi ui;
    LandingScreen screen;
    const LandingScreen::LiveSession live{"current", "train.py"};
    LandingScreen::Context ctx;
    ctx.live = &live;
    int requests = 0;
    float rect[4];
    ctx.after_bars = [&] {
        CHECK(screen.item_rect("status:event", rect));
        CHECK_FALSE(screen.item_rect("section:sessions", rect));
    };
    ctx.show_live = [&] {
        CHECK(screen.item_rect("section:sessions", rect));
        ++requests;
    };
    auto draw = [&] { screen.draw(ctx); };
    ui.frame(draw);
    caliper_ui::ControlPress press;
    press.offer("command:live");
    ui.frame(draw);
    REQUIRE(press.finish());
    CHECK(requests == 1);
    ui.frame(draw);
    CHECK(requests == 1);
}
