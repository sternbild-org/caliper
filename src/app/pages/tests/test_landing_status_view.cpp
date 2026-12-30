// Check the event window across changes of the pending label.
#include "app/pages/landing_status_view.h"

#include "app/pages/landing_event_log.h"
#include "app/pages/landing_observations.h"
#include "runtime/ui/control_press.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

#include <string>

TEST_CASE("The open Event Log stays visible when the pending label gives way to a new event") {
    HeadlessLandingUi ui;
    LandingStatusView status;
    LandingEventLog log;
    LandingObservations observations;
    const float bounds[4] = {};
    std::string pending = "Attaching to stream";
    auto draw = [&] {
        observations.clear();
        status.draw_status_bar({"", nullptr, log, pending, bounds, observations});
    };
    ui.frame(draw);
    caliper_ui::ControlPress press;
    press.offer("status:event");
    ui.frame(draw);
    REQUIRE(press.finish());
    CHECK(status.status_event() == pending);
    float rect[4];
    REQUIRE(observations.item_rect("event-log", rect));
    log.append({LandingEventLog::now_epoch(), "attached", "run"});
    pending.clear();
    ui.frame(draw);
    CHECK(status.status_event() == "attached  run");
    CHECK(observations.item_rect("event-log", rect));
}
