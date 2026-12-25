// Replay callbacks use the isolated inputs for both the panel and its generation.
#include "runtime/blueprint_runtime/blueprint_replay_source.h"

#include "core/session/values.h"

#include <doctest/doctest.h>

TEST_CASE("the replay resolves a panel and its generation against the same value store") {
    using namespace caliper_builder;
    ValueStore values;
    BlueprintCheckOptions options;
    options.resolve_panel = [&](const auto&, auto, const ChainContext& context) {
        CHECK(context.values == &values);
        PanelData result;
        result.generation = 7;
        return result;
    };
    options.panel_generation = [&](const auto&, auto, const ChainContext& context) {
        CHECK(context.values == &values);
        return 7;
    };
    const std::map<std::string, const PanelData*> fallback;
    caliper_host::ReplayPanelSource source(fallback, options, &values, nullptr, nullptr);
    const auto panel = source.resolve({}, "scores");
    REQUIRE(panel.generation == 7);
    CHECK(source.generation({}, "scores") == panel.generation);
}
