// Both report formats describe an empty catalog.
#include "cli/demo_report.h"

#include <doctest/doctest.h>

#include <sstream>

TEST_CASE("an empty catalog has a text report and a JSON array") {
    using namespace caliper_host;
    const DemoCatalogState state;
    std::ostringstream table, json;
    CHECK(write_demo_report(state, false, table) == 0);
    CHECK(write_demo_report(state, true, json) == 0);
    CHECK(table.str() == "no demos available\n");
    CHECK(json.str().find("\"demos\":[]") != std::string::npos);
}
