// The cursor and time window must see one complete revision of a sparse line.
#include "runtime/catalog_providers/live_catalog.h"

#include "caliper/live_views.h"
#include "core/blueprint/format.h"
#include "core/session/history.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

TEST_CASE("a series rewind removes the future from the cursor and time window") {
    using namespace caliper_builder;
    StepHistory history;
    const auto parsed = blueprint::parse_toml(
        "caliper_blueprint = 4\n[[source]]\nid = 'loss'\ncatalog = 'live:loss'\nhistory = 8\n");
    REQUIRE(parsed.ok());
    history.configure(parsed.blueprint);
    caliper_host::LiveCatalog::Options options;
    options.history = &history;
    caliper_host::LiveCatalog catalog(options);
    caliper_host::LiveCatalog::ViewFrame frame;
    frame.name = "loss";
    frame.kind = CALIPER_LIVE_KIND_SERIES;
    frame.has_payload = true;
    frame.dtype = DType::f32;
    const auto publish = [&](int64_t from, std::vector<int64_t> steps, std::vector<float> values) {
        frame.series_from = from;
        frame.series_steps = steps;
        frame.series_total = values.size();
        frame.shape = {static_cast<int64_t>(values.size())};
        frame.data = reinterpret_cast<const uint8_t*>(values.data());
        frame.payload_bytes = values.size() * sizeof(float);
        ++frame.updates;
        catalog.apply(true, "run", {frame});
    };
    SUBCASE("a rewind and repeat replace only their suffix") {
        publish(1, {1, 5, 11}, {1, 2, 3});
        publish(5, {5, 7}, {4, 5});
        publish(7, {7}, {6});
        const auto window = history.window("loss", 0, 11);
        REQUIRE(window.size() == 3);
        CHECK(window[0].first == 1);
        CHECK(window[1].first == 5);
        CHECK(window[1].second.element(0) == 4);
        CHECK(window[2].first == 7);
        CHECK(window[2].second.element(0) == 6);
        CHECK(history.cursor().latest == 7);
    }

    SUBCASE("a late viewer sees the prefix and a restart can reuse the update number") {
        publish(11, {1, 11}, {2, 4});
        CHECK(history.window("loss", 0, 11).size() == 2);
        frame.updates = 0;
        publish(3, {1, 3}, {2, 7});
        CHECK(history.cursor().latest == 3);
        // An incomplete revision cannot clear the previous line.
        publish(1, {1}, {8, 9});
        const auto window = history.window("loss", 0, 11);
        REQUIRE(window.size() == 2);
        CHECK(window[1].first == 3);
        CHECK(window[1].second.element(0) == 7);
    }
}
