// Reset dispatch reports the selection and toggle changes to the host in
// frame order. The sink copies events before the reset returns.
#include "runtime/live/live_views_draw.h"
#include "runtime/live/live_panel_store.h"

#include <doctest/doctest.h>

TEST_CASE("live points reset reports rotation before it clears the selected sample") {
    using namespace caliper_live_views;
    CaliperCore core;
    CaliperLiveViewsState store;
    core.live_views = &store;
    auto& view = store_panel(&core, std::make_unique<View>("cloud", CALIPER_LIVE_KIND_POINTS));
    view.panel.fit(view, 1.0f);
    REQUIRE_FALSE(view.panel.needs_fit());
    view.point_selection.select_linked(1, {0}, nullptr);
    const auto version = view.point_selection.version();
    REQUIRE(set_toggle(&core, "cloud", "rotate", true));
    std::vector<LiveEvent> events;
    set_event_sink(&core, [&](const LiveEvent& event) { events.push_back(event); });

    REQUIRE(reset_view(&core, "cloud"));
    REQUIRE(events.size() == 2);
    CHECK(events[0].view == "cloud");
    CHECK(std::string(events[0].type) == "toggle");
    CHECK(events[0].detail == R"({"name":"rotate","on":false})");
    CHECK(std::string(events[1].type) == "select");
    CHECK(events[1].detail == "{}");
    CHECK(view.panel.needs_fit());
    CHECK_FALSE(view.panel.rotating());
    CHECK(view.point_selection.flags().empty());
    CHECK(view.point_selection.count() == 0);
    CHECK(view.point_selection.version() == version + 1);
    REQUIRE(reset_view(&core, "cloud"));
    CHECK(events.size() == 2);
}
