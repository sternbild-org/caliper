// The approval cards in the real app (the hidden-app pattern of
// docs/development/testing.md): `caliper --hidden --api --api-port 0
// --workspace <dir>` runs as a child, with a command script that imports a
// small table, builds a blueprint of one panel, saves it and opens it, which shows
// the blueprint page. The real caliper-mcp then sends panel.create through an MCP
// tool call. The test reads the ID, decides the card in the hidden app
// through CALIPER_TEST_APPROVALS and follows approval events. POSIX
// only; without a Metal device the case says it is skipped.
#include <doctest/doctest.h>

#if !defined(_WIN32) && defined(CALIPER_MCP_EXE)

#include "protocol/env_gen.h"
#include "mcp_child.h"
#include "blueprint_test_workspace.h"
#include "../../../../tests/support/test_proc.h"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using nlohmann::json;
using caliper_builder::mcp::test::McpChild;
namespace {

std::string request_id(const json& result) {
    REQUIRE(result.at("isError") == true);
    const json reply = json::parse(result.at("content").at(0).at("text").get<std::string>());
    REQUIRE(reply.at("error").at("code") == "command.needs_approval");
    return reply.at("error").at("approval").get<std::string>();
}

void decide(const std::string& path, const std::string& line) {
    std::ofstream out(path, std::ios::app);
    out << line << "\n";
}

}  // namespace

TEST_SUITE("app") {
TEST_CASE("approval cards: an outside agent's panel.create over MCP waits in the hidden app, is approved and lands") {
    const char* exe = std::getenv(caliper_env::kTestCaliperExe);
    if (!exe || !*exe) {
        MESSAGE(caliper_env::kTestCaliperExe << " is not set: run the ctest entry caliper_approval_cards_app");
        return;
    }
    const std::string root = blueprint_test::fresh_dir("cards-app");
    const std::string ws = root + "/ws", data = root + "/data";
    blueprint_test::write_parquet(root + "/inputs/temps.parquet",
                             "SELECT range AS step, 20 + 3 * sin(range / 20.0) AS temp FROM range(300)");
    const std::vector<json> script = {
        {{"name", "data.import"}, {"args", {{"paths", {root + "/inputs/temps.parquet"}}, {"run", true}}}},
        {{"name", "blueprint.new"}, {"args", {{"title", "Temperatures"}}}},
        {{"name", "source.add"}, {"args", {{"id", "t"}, {"catalog", "table:temps"}}}},
        {{"name", "panel.create"},
         {"args", {{"id", "curve"}, {"primitive", "series"}, {"title", "Temperature"},
                   {"bind", {{"x", "t.step"}, {"y", {"t.temp"}}}}}}},
        {{"name", "instrument.save"}, {"args", {{"id", "temps-board"}}}},
        {{"name", "instrument.open"}, {"args", {{"id", "temps-board"}}}},
    };
    {
        std::ofstream out(root + "/build.jsonl");
        for (const json& j : script) out << j.dump() << "\n";
    }
    const std::string decisions = root + "/decisions.txt";
    { std::ofstream touch(decisions); }
    fs::create_directories(root + "/user-instruments");

    Proc p;
    REQUIRE(p.start(exe, {"--hidden", "--api", "--api-port", "0", "--workspace", ws},
                    {std::string(caliper_env::kDataDir) + "=" + data,
                     std::string(caliper_env::kUserInstrumentsDir) + "=" + root + "/user-instruments",
                     std::string(caliper_env::kWindowSize) + "=800x500",
                     std::string(caliper_env::kAgentOffline) + "=1",
                     std::string(caliper_env::kCommandScript) + "=" + root + "/build.jsonl",
                     std::string(caliper_env::kCommandResults) + "=" + root + "/build-results.jsonl",
                     std::string(caliper_env::kTestApprovals) + "=" + decisions}));
    REQUIRE_MESSAGE(p.read_until("[api] Caliper API on "), p.text);
    if (p.text.find("[renderer] metal") == std::string::npos) {
        const char* require = std::getenv(caliper_env::kRequireGpu);
        REQUIRE_MESSAGE(!(require && std::string(require) == "1"), p.text);
        MESSAGE("caliper --hidden --api: run skipped: no GPU (no Metal device)");
        p.stop();
        p.wait();
        return;
    }
    // The script line ends with its counts. A failed command does not end the app, thus the test
    // reads the whole line and then checks the counts.
    REQUIRE_MESSAGE(p.read_until("[session] script done: "), p.text);
    const size_t done_at = p.text.find("[session] script done: ");
    while (p.text.find('\n', done_at) == std::string::npos && !p.eof && !p.exited()) p.read_some(20);
    REQUIRE_MESSAGE(p.text.find("[session] script done: 6 commands, 0 failed") != std::string::npos, p.text);

    {
        McpChild child({"--api-file", data + "/api.json"}, {{caliper_env::kAgentOffline, "1"}});
        const auto create = request_id(child.call(2, "panel_create",
            {{"id", "rows"}, {"primitive", "table"}, {"title", "Rows"}, {"bind", {{"rows", "t"}}}}));
        REQUIRE_MESSAGE(p.read_until("panel.create (mcp) waiting"), p.text);
        const auto snapshot = [&](int message, const std::string& id) {
            const json page = child.call(message, "events_wait", {{"snapshot", true}, {"kinds", {"approval"}}})
                                  .at("structuredContent");
            REQUIRE(page["events"].size() == 1);
            CHECK(page["events"][0]["approval"] == id);
            CHECK(page["events"][0]["state"] == "requested");
            return page.at("cursor");
        };
        const auto answer = [&](int message, const json& cursor, const std::string& id, const std::string& state) {
            const json page = child.call(message, "events_wait",
                                         {{"cursor", cursor}, {"kinds", {"approval"}}, {"follow", true}})
                                  .at("structuredContent");
            REQUIRE(page["events"].size() == 1);
            CHECK(page["events"][0]["approval"] == id);
            CHECK(page["events"][0]["state"] == state);
        };
        const auto first = snapshot(6, create);
        // The open blueprint does not have the panel yet.
        const json before = child.call(3, "blueprint_get", json::object());
        INFO(before.dump());
        CHECK(before.at("structuredContent").at("json").at("panel").size() == 1);

        decide(decisions, "approve panel.create mcp");
        answer(7, first, create, "allowed");
        CHECK(p.read_until("panel.create (mcp) approved"));
        const json after = child.call(4, "blueprint_get", json::object());
        bool found = false;
        for (const json& panel : after.at("structuredContent").at("json").at("panel"))
            found = found || panel.at("id") == "rows";
        CHECK(found);

        // A panel.patch, denied.
        const auto patch = request_id(child.call(5, "panel_patch",
                                                 {{"id", "curve"}, {"patch", {{"title", "Temperature in C"}}}}));
        REQUIRE_MESSAGE(p.read_until("panel.patch (mcp) waiting"), p.text);
        const auto second = snapshot(8, patch);
        decide(decisions, "deny panel.patch mcp");
        answer(9, second, patch, "denied");
        CHECK(p.read_until("panel.patch (mcp) denied"));
        CHECK(child.finish().success());
    }

    p.stop();
    CHECK_MESSAGE(p.wait() == 0, p.text);
    CHECK(p.text.find("[session] command panel.create (mcp)") != std::string::npos);
    CHECK(p.text.find("[session] command panel.patch (mcp): command.denied") != std::string::npos);
}
}

#endif
