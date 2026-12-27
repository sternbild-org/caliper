// The planner handles a selection without a graph view.
#include "app/builder/builder_graph.h"

#include "app/builder/session_builder_port.h"
#include "runtime/interface_engine/luau_checks.h"
#include "blueprint_test_workspace.h"

#include <doctest/doctest.h>

TEST_CASE("A graph edit can request a selection without a view" * doctest::test_suite("components")) {
    using namespace caliper_host;
    auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), blueprint_test::fresh_dir("graph-edit"));
    REQUIRE(opened.error.ok());
    SessionBuilderPort port(*opened.session);
    const caliper_builder::blueprint::Blueprint blueprint;
    const nlohmann::json pieces;
    const std::vector<PaneSource> sources;
    const std::string focus;
    BuilderGraph graph(blueprint, pieces, port, sources, focus);
    CHECK_FALSE(graph.delete_selection(NodeEditorSelection{}));
    NodeAddRequest request;
    request.arg = "text";
    const auto edit = graph.add_node(request);
    REQUIRE(edit.plan.ok());
    CHECK_FALSE(edit.plan.select_node.empty());
    CHECK(blueprint.panels.empty());
}
