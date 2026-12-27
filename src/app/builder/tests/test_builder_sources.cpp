// The visible items refer to the latest piece list after a refresh.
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
