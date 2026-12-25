// The editor preserves a list when a single series remains.
#include "app/builder/builder_bindings.h"

#include <algorithm>

#include <doctest/doctest.h>

TEST_CASE("Removing a series keeps the other bindings in order" * doctest::test_suite("components")) {
    using caliper_host::BuilderBindings;
    caliper_builder::blueprint::Panel panel;
    panel.primitive = caliper_builder::blueprint::Primitive::series;
    auto& y = panel.bind["y"];
    y.list = true;
    y.bindings = {"first", "second"};
    CHECK(BuilderBindings::value(panel, "y", 0, "") == nlohmann::json::array({"second"}));
    CHECK(BuilderBindings::value(panel, "y", 1, "last") == nlohmann::json::array({"first", "last"}));
    const auto rows = BuilderBindings::rows(&panel);
    const auto added = std::find_if(rows.begin(), rows.end(), [](const auto& row) { return row.slot == "y" && row.add; });
    REQUIRE(added != rows.end());
    CHECK(added->index == 2);
}
