// The start screen's Event Log (src/app/pages/landing_screen.h): the newest
// event at the status bar's left, and the window that its control opens,
// headless with no GPU.
#include <doctest/doctest.h>

#include "../../../../tests/support/headless_landing_ui.h"
#include "app/pages/landing_screen.h"

TEST_CASE("landing screen: the status bar shows the newest event, and a click on it opens and closes the Event Log") {
    HeadlessLandingUi ui;
    LandingScreen landing;
    LandingScreen::Context ctx;
    ctx.renderer_name = "metal";
    auto draw = [&] { landing.draw(ctx); };
    float r[4] = {};
    ui.frame(draw);
    // Nothing to show yet: the place reads "Event Log" and opens the window.
    CHECK(landing.status_event().empty());
    REQUIRE(landing.item_rect("status:event", r));
    landing.log("scanned", "instruments", "2 found");
    landing.log("launch failed", "Probe", "the library did not load");
    ui.frame(draw);
    CHECK(landing.status_event() == "launch failed  Probe");
    REQUIRE(landing.item_rect("status:event", r));
    CHECK_FALSE(landing.item_rect("event-log", r));
    REQUIRE(landing.item_rect("status:event", r));
    ui.press("status:event", draw);
    ui.frame(draw);
    REQUIRE(landing.item_rect("event-log", r));
    REQUIRE(landing.item_rect("status:event", r));
    ui.press("status:event", draw);
    ui.frame(draw);
    CHECK_FALSE(landing.item_rect("event-log", r));
}

TEST_CASE("landing screen: the status bar skips the person's own navigation, which the Event Log keeps") {
    HeadlessLandingUi ui;
    LandingScreen landing;
    LandingScreen::Context ctx;
    ctx.renderer_name = "metal";
    auto draw = [&] { landing.draw(ctx); };
    float r[4] = {};
    // Only the person's own actions: the bar shows no entry, and its "Event
    // Log" opens the window, which lists them.
    landing.log_own("open", "Attention Map", "blueprint");
    landing.log_own("home", "Attention Map");
    ui.frame(draw);
    CHECK(landing.status_event().empty());
    CHECK(landing.log_size() == 2);
    REQUIRE(landing.item_rect("status:event", r));
    ui.press("status:event", draw);
    ui.frame(draw);
    CHECK(landing.item_rect("event-log", r));
    REQUIRE(landing.item_rect("status:event", r));
    ui.press("status:event", draw);
    ui.frame(draw);
    CHECK_FALSE(landing.item_rect("event-log", r));
    // An event before them shows, and the navigation after it does not hide it.
    landing.log("saved", "run-42");
    landing.log_own("open", "Run 42", "blueprint");
    landing.log_own("home", "Run 42");
    ui.frame(draw);
    CHECK(landing.status_event() == "saved  run-42");
    REQUIRE(landing.item_rect("status:event", r));
    CHECK(landing.log_size() == 5);
}
