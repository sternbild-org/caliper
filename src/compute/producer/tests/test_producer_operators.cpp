#include <doctest/doctest.h>
#include "operator_source.h"

TEST_CASE("operators: the built-in WGSL sources are in the source tree") {
    const std::string surface = operator_wgsl("surface"), path = operator_wgsl("path");
    if (surface.empty()) {
        MESSAGE("the source tree is not above the working directory; the device cases skip");
        return;
    }
    CHECK(surface.find("struct Params") != std::string::npos);
    CHECK(path.find("struct Params") != std::string::npos);
}
