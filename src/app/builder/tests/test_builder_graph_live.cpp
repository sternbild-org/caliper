// State and control commands retain the value and the UI origin.
#include "app/builder/builder_graph_live.h"

#include <doctest/doctest.h>

TEST_CASE("Live graph actions distinguish state and control IDs" * doctest::test_suite("components")) {
    using caliper_host::GraphLiveCommand;
    const auto state = GraphLiveCommand::state("flag", true);
    CHECK(state.command.name == "state.set");
    CHECK(state.command.origin == caliper_builder::CommandOrigin::ui);
    CHECK(state.command.args.at("id") == "flag");
    CHECK(state.command.args.at("value") == true);
    const auto control = GraphLiveCommand::control("level", 0.5);
    CHECK(control.command.name == "control.set");
    CHECK(control.command.origin == caliper_builder::CommandOrigin::ui);
    CHECK(control.command.args.at("id") == "level");
    CHECK(control.command.args.at("value") == 0.5);
}
