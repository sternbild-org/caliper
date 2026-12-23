// The sidecar edits a preview while the app draws the instrument.
// Only the interface can commit that edit. Exit must release the editor
// and the agent at either stage of the turn.
#include "blueprint_test_workspace.h"

#include <core/commands/journal.h>
#include <doctest/doctest.h>
#include "../../../../tests/support/scripted_app.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef _WIN32

using namespace blueprint_test;
using nlohmann::json;

namespace {

constexpr const char* fake_key = "sk-ant-api03-TESTONLY-inline-app-0123456789abcdef-fakeAA";
constexpr const char* prompt = "patience event; tab run42-dashboard; press panel:curves; key cmd+k; "
                               "until prompt; press widget:prompt; type Use a linear y axis";
const std::string preview = std::string(prompt) + "; key enter; until preview";

json linear_steps() {
    return json::array(
        {{{"message",
           {{"content", json::array({{{"type", "tool_use"}, {"id", "toolu_1"}, {"name", "panel_patch"},
                                      {"input", {{"id", "curves"}, {"patch", {{"options", {{"y_log", false}}}}}}}}})},
            {"stop_reason", "tool_use"},
            {"usage", {{"input_tokens", 30}, {"output_tokens", 12}}}}}},
         {{"message",
           {{"content", json::array({{{"type", "text"}, {"text", "Turns off the log scale of the y axis."}}})},
            {"stop_reason", "end_turn"},
            {"usage", {{"input_tokens", 30}, {"output_tokens", 12}}}}}}});
}

// The same saved workspace and sidecar serve the commit and both exits.
bool run_widget(const std::string& root, const std::string& script, bool terminate_on_done) {
    const char* exe = std::getenv("CALIPER_TEST_CALIPER_EXE");
    if (!exe || !*exe || std::string(CALIPER_BUILDER_TEST_PYTHON).empty()) {
        std::printf("caliper_widget_app skipped: needs CALIPER_TEST_CALIPER_EXE and CALIPER_BUILDER_TEST_PYTHON\n");
        return false;
    }
    const auto ws = root + "/ws";
    {
        auto session = dashboard_workspace(ws, root + "/data-files");
        ok(*session, "instrument.save", {{"id", "run42-dashboard"}, {"overwrite", true}});
        session->close();
    }
    std::filesystem::create_directories(root + "/data");
    std::filesystem::create_directories(root + "/apps");
    const auto turns = root + "/script.json";
    std::ofstream(turns) << json{{"steps", linear_steps()}, {"record", root + "/requests.jsonl"}, {"backoff_scale", 0}}.dump();
    Proc app;
    REQUIRE(app.start(exe, {"--hidden", "--api", "--api-port", "0", "--workspace", ws},
                      {"CALIPER_DATA_DIR=" + root + "/data", "CALIPER_USER_INSTRUMENTS_DIR=" + root + "/apps",
                       "CALIPER_AUTOLAUNCH=local.run42-dashboard", "CALIPER_AGENT_OFFLINE=1",
                       "CALIPER_AGENT_PYTHON=" CALIPER_BUILDER_TEST_PYTHON, "CALIPER_AGENT_TEST_SCRIPT=" + turns,
                       std::string("ANTHROPIC_API_KEY=") + fake_key, "ANTHROPIC_BASE_URL=", "ANTHROPIC_AUTH_TOKEN=",
                       "CALIPER_TEST_BLUEPRINT_UI=" + script}));
    const int code = caliper_test::script_exit(app, terminate_on_done);
    if (app.text.find("[renderer] metal") == std::string::npos) {
        std::printf("caliper_widget_app skipped: no Metal device\n");
        return false;
    }
    REQUIRE(app.text.find("[ui] done") != std::string::npos);
    REQUIRE(code == 0);   // Proc returns -1 if a signal killed the process.
    return true;
}

}  // namespace

TEST_CASE("widget app: the interface commits the agent edit and the request excludes the key" *
          doctest::test_suite("app")) {
    const std::string root = fresh_dir("widget-app");
    if (!run_widget(root, preview + "; key enter; until applied; quit", false)) return;
    const auto record = root + "/requests.jsonl";
    REQUIRE(std::filesystem::is_regular_file(record));
    CHECK_FALSE(read_text(record).empty());
    CHECK(read_text(record).find(fake_key) == std::string::npos);
    const auto journal = caliper_builder::read_journal(root + "/ws/journal/commands.jsonl");
    std::vector<std::string> edits;
    int commits = 0;
    for (const auto& e : journal.events) {
        if (e.name == "preview.commit" && e.origin == caliper_builder::CommandOrigin::ui && e.ok) ++commits;
        if (e.name == "panel.patch" && e.origin == caliper_builder::CommandOrigin::agent && e.ok)
            edits.push_back(e.group);
    }
    CHECK(commits == 1);
    REQUIRE(edits.size() == 1);
    CHECK(edits.front().rfind("widget-", 0) == 0);
}

TEST_CASE("widget app: exit with an active prompt releases the editor" * doctest::test_suite("app")) {
    run_widget(fresh_dir("widget-quit-prompt"), prompt, true);
}

TEST_CASE("widget app: exit with a pending preview releases the agent" * doctest::test_suite("app")) {
    run_widget(fresh_dir("widget-quit-preview"), preview, true);
}

#endif
