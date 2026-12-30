// Check the connection between a filtered demo row and its source entry.
#include "app/pages/landing_demo_model.h"

#include <doctest/doctest.h>

#include <vector>

TEST_CASE("the demo list selects the first visible match and retains its action requests") {
    std::vector<LandingDemoModel::Entry> entries(2);
    entries[0].demo.id = "first";
    entries[1].demo.id = "second";
    entries[1].demo.part_names = {"Gradient"};
    LandingDemoModel demos;
    demos.select("first");
    demos.rebuild(entries, "gradient");
    demos.keep_selection();
    REQUIRE(demos.rows().size() == 1);
    CHECK(demos.rows().front() == 1);
    CHECK(demos.selected() == "second");
    CHECK(demos.find_selected(entries) == &entries[1]);

    demos.request_update("first");
    demos.request_launch("second");
    CHECK(demos.take_update() == "first");
    CHECK(demos.take_launch() == "second");
    CHECK(demos.take_launch().empty());
}
