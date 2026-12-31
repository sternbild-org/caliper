// Check the Markdown that an agent reads from the documentation build.
#include "../../../../tests/support/mcp_child.h"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

TEST_CASE("the server returns the Hello World manifest inside the example block") {
    const auto root = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT);
    std::ifstream file(root / "examples/hello_world/hello_world.caliper.toml");
    REQUIRE(file);
    const std::string manifest(std::istreambuf_iterator<char>{file}, {});

    caliper_builder::mcp::test::McpChild child({"--docs", CALIPER_MCP_DOCS_DIR});
    const auto reply = child.request("page", "resources/read", {{"uri", "caliper://docs/instruments/manifest.md"}});
    const auto text = reply.at("result").at("contents").front().at("text").get<std::string>();
    CHECK(text.find("```toml\n" + manifest + "\n```") != std::string::npos);
}
