// The requirement list keeps the first occurrence of each license.
#include "cli/demo_requirements.h"

#include <doctest/doctest.h>

TEST_CASE("a demo combines its own license and the download licenses in catalog order") {
    using namespace caliper_host;
    DemoSpec spec;
    spec.license = " MIT ";
    spec.downloads.emplace_back().license = "Apache-2.0";
    spec.downloads.emplace_back().license = "MIT";
    const auto licenses = compute_combined_licenses(spec);
    REQUIRE(licenses.size() == 2);
    CHECK(licenses.front() == "MIT");
    CHECK(licenses.back() == "Apache-2.0");
}
