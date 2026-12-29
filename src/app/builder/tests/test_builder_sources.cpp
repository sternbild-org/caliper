// The Sources list reflects catalog updates and filters.
#include "app/builder/builder_sources.h"

#include <doctest/doctest.h>

TEST_CASE("A filtered palette replaces its rows with the latest piece revision" * doctest::test_suite("components")) {
    caliper_host::BuilderSources sources;
    sources.set_filter("plot");
    auto pieces = nlohmann::json::array({{{"name", "Plot"}, {"version", 1}}, {{"name", "Key"}}});
    sources.rebuild(nullptr, {}, nullptr, {{"pieces", pieces}});
    REQUIRE(sources.list_items().size() == 1);
    CHECK(sources.list_items().front().source->key == "piece:library/Plot@1");
    pieces[0]["version"] = 2;
    sources.rebuild(nullptr, {}, nullptr, {{"pieces", pieces}});
    REQUIRE(sources.list_items().size() == 1);
    CHECK(sources.list_items().front().source->key == "piece:library/Plot@2");
}

TEST_CASE("Sources includes every metric run before and after a filter" * doctest::test_suite("components")) {
    caliper_builder::FrameCatalog catalog;
    for (int run = 1; run <= 10000; ++run) {
        auto& entry = catalog.entries["metric:" + std::to_string(run) + "/loss"];
        entry.kind = caliper_builder::CatalogKind::metric;
        entry.origin.run = run;
        entry.origin.tag = "loss";
        entry.name = "loss";
    }
    caliper_host::BuilderSources sources;
    sources.rebuild(nullptr, {}, &catalog, {});
    const auto& runs = sources.list_items();
    REQUIRE(runs.size() == catalog.entries.size());
    CHECK(runs.front().run == 10000);
    CHECK(runs.back().run == 1);
    sources.set_filter("Run 9999");
    REQUIRE(sources.list_items().size() == 2);
    CHECK(sources.list_items().front().run == 9999);
    CHECK(sources.list_items().back().nested);
    sources.set_filter("");
    CHECK(sources.list_items().size() == catalog.entries.size());
}
