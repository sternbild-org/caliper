// The result keeps one copy of each replay warning per panel and names the fixture.
#include "runtime/blueprint_runtime/blueprint_check_result.h"

#include <doctest/doctest.h>

TEST_CASE("a replay warning occurs once per panel in the merged result") {
    caliper_host::BlueprintCheckResult probe;
    probe.set_fixture("empty", 640, 400);
    probe.record_heap_warning("trace");
    probe.record_heap_warning("trace");
    caliper_host::BlueprintCheckResult result;
    result.merge(probe, 640, 400);
    REQUIRE(result.checks.size() == 1);
    REQUIRE(result.checks.front().lint.size() == 1);
    REQUIRE(result.lint.size() == 1);
    CHECK(result.lint.front().where == "panel.trace");
    CHECK(result.lint.front().message == "empty 640x400: " + probe.lint.front().message);
}
