// Check the diagnostic lines that a client reads when caliper-mcp rejects its arguments.
#include <core/platform/subprocess.h>

#include <doctest/doctest.h>

#include <sstream>
#include <string>

using namespace caliper_builder::acp;

TEST_CASE("caliper-mcp prefixes both lines of a usage error") {
    SpawnOptions options;
    SUBCASE("unknown argument") { options.argv = {CALIPER_MCP_EXE, "--bogus-flag"}; }
    SUBCASE("missing value") { options.argv = {CALIPER_MCP_EXE, "--docs"}; }
    SUBCASE("invalid origin") { options.argv = {CALIPER_MCP_EXE, "--origin", "ui"}; }
    SUBCASE("line break in an unknown argument") { options.argv = {CALIPER_MCP_EXE, "--bad\r\nflag"}; }

    RunLimits limits;
    limits.timeout_ms = -1;
    const RunResult result = run_process(options, limits);
    REQUIRE(result.error.ok());
    CHECK(result.status.exited);
    CHECK(result.status.code == 2);
    CHECK(result.out.empty());

    std::istringstream diagnostics(result.err);
    std::string line;
    int count = 0;
    while (std::getline(diagnostics, line)) {
        CAPTURE(line);
        CHECK(line.rfind("caliper-mcp: ", 0) == 0);
        if (++count == 2) CHECK(line.find("caliper-mcp --help") != std::string::npos);
    }
    CHECK(count == 2);
}
