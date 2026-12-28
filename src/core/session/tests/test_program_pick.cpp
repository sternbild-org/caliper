// A headless session owns the frame and the event stream. The test submits
// commands on the session thread and checks each reply against its schema.
#include "core/session/tests/helpers.h"
#include "support/builder/panel.h"

#include <core/session/history.h>

#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <vector>

using namespace caliper_builder;
using namespace session_test;

TEST_CASE("events.wait reports the resource step that the frame shows for a program pick") {
    auto s = open_session(fresh_dir("program-pick") + "/workspace");
    ok(*s, "blueprint.new");
    ok(*s, "source.add", {{"id", "values"}, {"catalog", "live:values"}});
    ok(*s, "panel.create", caliper_test::panel_args("world", "scene", {{"scene", "live:model"}}));
    ok(*s, "program.create", {{"id", "cloud"}, {"panel", "world"}, {"piece", {{"name", "points"}, {"version", 1}}},
                              {"bind", {{"positions", "live:positions"}, {"values", "live:values"}}}});

    // The source has a step between two versions of the item map. The frame
    // must use the earlier version at that cursor.
    ResourceVersion points;
    points.count = 1;
    points.stride = 32;  // One Point in the buffer of points@1, with its WGSL padding.
    points.bytes = std::make_shared<const std::vector<std::uint8_t>>(points.stride, 0);
    for (const auto step : {1, 3}) {
        points.step = step;
        s->history().append_resource("cloud", "points", kResourceKeepDefault, {}, points);
    }
    const auto values = TensorData::from_bytes(DType::f32, {1}, std::vector<std::uint8_t>(sizeof(float)));
    REQUIRE(values.error.ok());
    s->history().append("live:values", 2, values.tensor);
    ok(*s, "cursor.set", {{"step", 2}});
    const auto page = s->publish_frame()->page;
    REQUIRE(page);
    REQUIRE(page->cursor.step == 2);
    REQUIRE(page->resources.size() == 1);
    const auto& shown = page->resources.front().at;
    REQUIRE(shown);
    REQUIRE(shown->step == 1);

    ok(*s, "selection.set", {{"panel", "world"}, {"program", "cloud"}, {"item", 0}});
    const auto reply = ok(*s, "events.wait", {{"kinds", {"pick"}}});
    REQUIRE(reply.at("events").size() == 1);
    const auto& pick = reply.at("events").front();
    CHECK(pick.at("program") == "cloud");
    CHECK(pick.at("item") == 0);
    REQUIRE(pick.contains("step"));
    CHECK(pick.at("step") == shown->step);
}
