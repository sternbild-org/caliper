// This process has no host registration object. Its private workspace
// must stay absent when the session refuses to start.
#include "core/session/session.h"
#include "protocol/caliper_codes.gen.h"

#include <doctest/doctest.h>
#include <filesystem>

TEST_CASE("a session without a Luau provider refuses to open before it creates the workspace") {
    const auto workspace = std::filesystem::path(CALIPER_BUILDER_TEST_TMP) / "workspace";
    REQUIRE_FALSE(std::filesystem::exists(workspace));
    const auto opened = caliper_builder::Session::open(workspace.string());
    CHECK_FALSE(opened.session);
    CHECK(opened.error.code == caliper_codes::kSessionOpenFailed);
    CHECK(opened.error.message.find("Luau") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(workspace));
}
