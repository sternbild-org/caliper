// Each view keeps its own pending selection.
#include "app/builder/builder_graph_view.h"

#include <doctest/doctest.h>

TEST_CASE("Leaving the graph keeps the selection request in that view" * doctest::test_suite("components")) {
    caliper_host::BuilderGraphView first, second;
    first.request_node("panel:plot");
    first.leave();
    CHECK(first.selection().pending() == "panel:plot");
    CHECK(second.selection().pending().empty());
    first.request_clear();
    CHECK(first.selection().needs_clear());
    CHECK_FALSE(second.selection().needs_clear());
}
