// A plot reset reports the switches that changed, in host event order.
#include "runtime/live/live_plots.h"

#include <doctest/doctest.h>

#include <string>
#include <vector>

namespace caliper_live_views {

TEST_CASE("a plot reset reports follow before the linear scale and sends no repeat") {
    Plots plots;
    plots.set_follow(false);
    plots.set_log(true);
    std::vector<LiveEvent> events;
    const EventSink sink = [&](const LiveEvent& event) { events.push_back(event); };

    plots.reset_plot(sink, "loss");
    REQUIRE(events.size() == 2);
    CHECK(std::string(events[0].type) == "toggle");
    CHECK(events[0].detail == R"({"name":"follow","on":true})");
    CHECK(events[1].detail == R"({"name":"log","on":false})");
    CHECK(plots.follow);
    CHECK_FALSE(plots.log_y);

    plots.reset_plot(sink, "loss");
    CHECK(events.size() == 2);
}

TEST_CASE("a plot reset reports the cleared selection after the switches") {
    Plots plots;
    plots.set_follow(false);
    plots.set_log(true);
    plots.sel_s0 = 2;
    plots.sel_s1 = 5;
    std::vector<LiveEvent> events;
    const EventSink sink = [&](const LiveEvent& event) { events.push_back(event); };

    plots.reset_plot(sink, "loss");
    REQUIRE(events.size() == 3);
    CHECK(events[0].detail == R"({"name":"follow","on":true})");
    CHECK(events[1].detail == R"({"name":"log","on":false})");
    CHECK(std::string(events[2].type) == "select");
    CHECK(events[2].detail == "{}");
    CHECK(plots.sel_s0 == plots.sel_s1);
}

}  // namespace caliper_live_views
