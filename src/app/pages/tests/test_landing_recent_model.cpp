// Check project selection across filters and the order of pending actions.
#include "app/pages/landing_recent_model.h"

#include "app/pages/recent_workspaces.h"

#include <doctest/doctest.h>

#include <vector>

TEST_CASE("a requested recent project waits for a matching row") {
    const std::vector<caliper_host::RecentProject> recent{{"Alpha"}, {"Beta"}};
    LandingRecentModel projects;
    projects.select_when_visible("Beta");
    projects.rebuild(&recent, 1, "Alpha", "alpha");
    projects.keep_selection("Alpha");
    CHECK(projects.selected() == "Alpha");
    CHECK(projects.text() == "Alpha:OPEN");
    projects.rebuild(&recent, 1, "Alpha", "");
    projects.keep_selection("Alpha");
    CHECK(projects.selected() == "Beta");
    REQUIRE(projects.rows().size() == 2);
    projects.open(projects.rows().front());
    CHECK(projects.take_open() == "Alpha");
    CHECK(projects.take_open().empty());
    CHECK(projects.selected() == "Alpha");
}
