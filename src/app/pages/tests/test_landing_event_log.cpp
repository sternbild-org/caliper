// Check which events remain visible in the window and on Home.
#include "app/pages/landing_event_log.h"

#include <doctest/doctest.h>

TEST_CASE("Home shows the latest ordinary event while the log retains later actions") {
    LandingEventLog log;
    CHECK(log.newest_event() == nullptr);
    log.append({1.0, "open", "First", {}, LandingEventLog::Kind::own});
    CHECK(log.newest_event() == nullptr);
    log.append({2.0, "scan", "projects", "two found"});
    log.append({3.0, "open", "Second", "project", LandingEventLog::Kind::own});

    REQUIRE(log.lines().size() == 3);
    CHECK(log.lines().back().detail == "project");
    REQUIRE(log.newest_event() != nullptr);
    CHECK(log.newest_event()->time_sec == 2.0);
    CHECK(log.newest_event()->detail == "two found");
}

TEST_CASE("the start screen retains the newest 500 entries") {
    LandingEventLog log;
    for (int i = 0; i <= 500; ++i)
        log.append({static_cast<double>(i), "scan", {}, {}});
    REQUIRE(log.lines().size() == 500);
    CHECK(log.lines().front().time_sec == 1.0);
    CHECK(log.lines().back().time_sec == 500.0);
}
