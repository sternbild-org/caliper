// These tests check how the live catalog reports samples without step stamps.
// The frame thread publishes borrowed series data. Check the catalog note and the steps that each source keeps.
#include <doctest/doctest.h>

#include "runtime/catalog_providers/live_catalog.h"

#include <caliper/live_views.h>
#include <core/session/history.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using namespace caliper_builder;
using caliper_host::LiveCatalog;

namespace {

LiveCatalog::ViewFrame series(const char* name, std::uint64_t updates, const std::vector<float>& values,
                              std::vector<std::int64_t> stamps) {
    LiveCatalog::ViewFrame view;
    view.name = name;
    view.kind = CALIPER_LIVE_KIND_SERIES;
    view.updates = updates;
    view.has_payload = true;
    view.shape = {static_cast<std::int64_t>(values.size())};
    view.data = reinterpret_cast<const std::uint8_t*>(values.data());
    view.payload_bytes = values.size() * sizeof(float);
    view.series_total = values.size();
    view.series_steps = std::move(stamps);
    return view;
}

}  // namespace

TEST_CASE("series history distinguishes absent stamps from gaps between steps") {
    blueprint::Blueprint blueprint;
    for (const std::string id : {"act", "quiet"}) {
        auto& source = blueprint.sources.emplace_back();
        source.id = id;
        source.catalog = "live:" + id;
        source.history = kDefaultLiveDepth;
    }
    StepHistory history;
    history.configure(blueprint);
    LiveCatalog::Options options;
    options.history = &history;
    LiveCatalog catalog(options);

    const std::vector<std::int64_t> steps{0, 10, 20, 30, 60, 70};
    const std::vector<float> initial{0, 1, 2, 3}, values{0, 1, 2, 3, 4, 5, 6, 7}, other{10, 11, 12, 13, 16, 17};
    const auto quiet = series("quiet", 1, other, steps);
    catalog.apply(true, "run", {series("act", 1, initial, {0, 10, 20, 30}), quiet});
    const auto partial = series("act", 2, values, {0, 10, 20, 30, INT64_MIN, INT64_MIN, 60, 70});
    catalog.apply(true, "run", {partial, quiet});
    const auto published = catalog.describe("live:act");
    REQUIRE(published.entry);
    CHECK_FALSE(published.entry->warnings.empty());

    catalog.apply(true, "run", {partial, quiet});
    const auto check_history = [&](const char* id, const std::vector<float>& expected) {
        const auto kept = history.window(id, INT64_MIN, INT64_MAX);
        REQUIRE(kept.size() == steps.size());
        for (std::size_t i = 0; i < steps.size(); ++i) {
            CHECK(kept[i].first == steps[i]);
            CHECK(kept[i].second.element(0) == expected[i]);
        }
    };
    check_history("act", {0, 1, 2, 3, 6, 7});
    check_history("quiet", other);
    const auto sparse = catalog.describe("live:quiet");
    REQUIRE(sparse.entry);
    CHECK(sparse.entry->warnings.empty());
    const auto repeated = catalog.describe("live:act");
    REQUIRE(repeated.entry);
    CHECK(repeated.entry->warnings == published.entry->warnings);
    REQUIRE(repeated.entry->warnings.size() == 1);
    CHECK(repeated.entry->warnings.front().find("Step history omits") != std::string::npos);
    CHECK(repeated.entry->warnings.front().find("no step stamp") != std::string::npos);

    catalog.apply(true, "run", {series("act", 3, values, {0, 10, 20, 30, 40, 50, 60, 70}), quiet});
    const auto complete = catalog.describe("live:act");
    REQUIRE(complete.entry);
    CHECK(complete.entry->warnings.empty());
}

TEST_CASE("series history keeps the lost prefix warning after an unstamped value leaves the view") {
    StepHistory history;
    LiveCatalog::Options options;
    options.history = &history;
    LiveCatalog catalog(options);

    // The first value left the stream before attachment. The next value has no stamp.
    const std::vector<float> initial{1, 2, 3}, next{2, 3, 4};
    auto partial = series("act", 1, initial, {INT64_MIN, 20, 30});
    partial.series_total = 4;
    catalog.apply(true, "run", {partial});
    const auto first = catalog.describe("live:act");
    REQUIRE(first.entry);
    REQUIRE(first.entry->warnings.size() == 1);
    CHECK(first.entry->warnings.front().find("before step 20") != std::string::npos);
    CHECK(first.entry->warnings.front().find("no step stamp") != std::string::npos);

    auto complete = series("act", 2, next, {20, 30, 40});
    complete.series_total = 5;
    catalog.apply(true, "run", {complete});
    const auto slid = catalog.describe("live:act");
    REQUIRE(slid.entry);
    REQUIRE(slid.entry->warnings.size() == 1);
    CHECK(slid.entry->warnings.front().find("before step 20") != std::string::npos);
    CHECK(slid.entry->warnings.front().find("no step stamp") == std::string::npos);
}
