// A scale change keeps a request for an added node until the document changes.
#include "app/builder/node_editor_selection.h"

#include <doctest/doctest.h>

TEST_CASE("The next graph selection belongs to one document" * doctest::test_suite("components")) {
    caliper_host::NodeEditorSelection selection;
    selection.request_node("panel:p1");
    selection.reset(false);
    CHECK(selection.pending() == "panel:p1");
    selection.added("panel:p1");
    CHECK(selection.pending().empty());
    CHECK(selection.node() == "panel:p1");
    selection.add_node("panel:p1");
    selection.add_link("wire");
    selection.request_node("panel:p2");
    selection.reset(true);
    CHECK(selection.needs_clear());
    CHECK(selection.pending().empty());
    CHECK(selection.node().empty());
    CHECK(selection.nodes().empty());
    CHECK(selection.links().empty());
}
