// A scene can use different numbers for the hover key and the displayed item.
#include "runtime/live/live_panel_events.h"

#include <doctest/doctest.h>

#include <string>
#include <vector>

namespace caliper_live_views {

TEST_CASE("a panel reports the same key again after the pointer leaves") {
    PanelEvents events;
    events.set_hover_item(3);
    std::vector<LiveEvent> reports;
    const EventSink sink = [&](const LiveEvent& event) { reports.push_back(event); };
    const auto detail = [&] { return Detail().integer("item", events.hover_item()).str(); };

    // The panel remembers a key even when the host has no sink.
    events.emit_hover({}, "scene", 7, detail);
    events.emit_hover(sink, "scene", 7, detail);
    CHECK(reports.empty());

    events.leave();
    events.emit_hover(sink, "scene", 7, detail);
    REQUIRE(reports.size() == 1);
    CHECK(reports.front().view == "scene");
    CHECK(std::string(reports.front().type) == "hover");
    CHECK(reports.front().detail == R"({"item":3})");
}

}  // namespace caliper_live_views
