#include <doctest/doctest.h>

#include "../../../../tests/support/headless_landing_ui.h"
#include "app/pages/landing_screen.h"

TEST_CASE("landing screen: the pending stream replaces the status line without a query or a log entry") {
    HeadlessLandingUi ui;
    LandingScreen landing;
    LandingScreen::Context ctx;
    ctx.renderer_name = "metal";
    auto draw = [&] { landing.draw(ctx); };
    landing.log("attached", "previous");
    landing.set_attaching({"http://127.0.0.1/?session=hidden"});
    ui.frame(draw);
    CHECK(landing.status_event() == "Attaching to http://127.0.0.1/");
    landing.set_attaching({});
    ui.frame(draw);
    CHECK(landing.status_event() == "attached  previous");
    CHECK(landing.log_size() == 1);
}
