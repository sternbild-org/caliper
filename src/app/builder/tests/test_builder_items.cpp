// The body pass keeps only the page bar items.
#include "app/builder/builder_items.h"

#include <doctest/doctest.h>

TEST_CASE("The two draw passes replace their own rectangles" * doctest::test_suite("components")) {
    caliper_host::BuilderItems items;
    items.put("bar:build", {});
    items.put("bar:graph", {});
    items.put("bar:canvas", {});
    items.put("graph:add", {});
    items.clear_body();
    REQUIRE(items.names().size() == 1);
    CHECK(items.find("bar:build"));
    items.put("graph:add", {1, 2, 3, 4});
    items.put("graph:add", {5, 6, 7, 8});
    items.clear_bar();
    CHECK_FALSE(items.find("bar:build"));
    REQUIRE(items.find("graph:add"));
    CHECK(items.find("graph:add")->x == 5);
    items.clear();
    CHECK(items.names().empty());
}
