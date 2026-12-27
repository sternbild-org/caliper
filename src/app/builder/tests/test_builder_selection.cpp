// The selected source follows its catalog row into the blueprint.
#include "app/builder/builder_selection.h"

#include <doctest/doctest.h>

TEST_CASE("A new blueprint source keeps the selected column and focus" * doctest::test_suite("components")) {
    caliper_host::BuilderSelection selection;
    selection.select("data", "x");
    selection.focus_source("data");
    selection.propose("data", "input");
    REQUIRE(selection.proposed_id("data"));
    CHECK(*selection.proposed_id("data") == "input");
    selection.added("data", "input");
    CHECK_FALSE(selection.proposed_id("data"));
    CHECK(selection.row() == "blueprint:input");
    CHECK(selection.source() == selection.row());
    CHECK(selection.column() == "x");
    selection.focus_panel("plot");
    CHECK(selection.source().empty());
    CHECK(selection.sync_page() == "plot");
    selection.clear_focus();
    CHECK(selection.page_focus() == "plot");
}
