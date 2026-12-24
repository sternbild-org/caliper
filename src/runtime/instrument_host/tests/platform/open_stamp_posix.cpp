#include "runtime/instrument_host/tests/platform/open_stamp.h"
#include "protocol/platform/process.h"
#include <doctest/doctest.h>
#include <fstream>
#include <sstream>

void with_open_stamp(const std::filesystem::path& stamp, const std::function<void()>& update) {
    std::ifstream held(stamp, std::ios::binary);
    REQUIRE(held.good());

    update();

    std::ostringstream old_text;
    old_text << held.rdbuf();
    CHECK(old_text.str().find("schema = 1") != std::string::npos);
}

TEST_CASE("instrument path uses the shell path separator") {
    CHECK(caliper::platform::path_list_separator() == ':');
}
