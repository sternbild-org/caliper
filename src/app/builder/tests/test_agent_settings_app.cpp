// A change of model must revoke the old agent's access before the next prompt.
#include "protocol/env_gen.h"

#include "blueprint_test_workspace.h"

#include <core/platform/subprocess.h>

#include <doctest/doctest.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace blueprint_test;
namespace acp = caliper_builder::acp;

#ifndef _WIN32

namespace {

bool metal(const std::string& err) { return err.find("[renderer] metal") != std::string::npos; }

}  // namespace

TEST_CASE("agent settings app: a changed setting ends the widget agent at once, and the next ⌘K makes it anew" *
          doctest::test_suite("app")) {
    const char* exe = std::getenv(caliper_env::kTestCaliperExe);
    if (!exe || !*exe) {
        std::printf("caliper_agent_settings_app skipped: needs %s\n", caliper_env::kTestCaliperExe);
        return;
    }
    if (std::string(CALIPER_BUILDER_TEST_PYTHON).empty()) {
        std::printf("caliper_agent_settings_app skipped: the widget agent needs CALIPER_BUILDER_TEST_PYTHON\n");
        return;
    }
    const char* offline = std::getenv(caliper_env::kAgentOffline);
    REQUIRE_MESSAGE((offline && std::string(offline) == "1"), "run this test through ctest, which sets the switch");
    const std::string root = fresh_dir("agent-settings-change");
    const std::string ws = root + "/ws";
    {
        auto s = dashboard_workspace(ws, root + "/data-files");
        ok(*s, "instrument.save", {{"id", "run42-dashboard"}, {"overwrite", true}});
        s->close();
    }
    const std::string data = root + "/data";
    std::filesystem::create_directories(data);
    std::filesystem::create_directories(root + "/apps");
    // ⌘K with no provider, then Setup; choosing a preset with the prompt still
    // open closes it at once. ⌘K after the settings close makes the agent from
    // them (a server on loopback, which is never asked anything here), and
    // holds an API file of the sidecar's own; changing the model again drops
    // that agent at once, and its file and token go with it.
    const std::string files = "files " + data + " api-agent- ";
    acp::SpawnOptions o;
    o.argv = {exe, "--hidden", "--api", "--api-port", "0", "--workspace", ws};
    o.env = {{caliper_env::kDataDir, data},
             {caliper_env::kUserInstrumentsDir, root + "/apps"},
             {caliper_env::kWindowSize, "960x600"},
             {caliper_env::kAutolaunch, "local.run42-dashboard"},
             {caliper_env::kAgentOffline, "1"},
             {caliper_env::kAgentPython, CALIPER_BUILDER_TEST_PYTHON},
             {caliper_env::kTestBlueprintUi,
              "wait 60; focus curves; wait 3; key cmd+k; until unavailable; " + files + "0; widget Setup; "
              "settings until open; settings preset ollama; until idle; settings model local-model; settings close; "
              "wait 3; key cmd+k; until prompt; " + files + "1; settings model other-model; until idle; " + files +
              "0; key cmd+k; until prompt; " + files + "1; quit"},
             {caliper_env::kExitAfter, "100"}};
    o.env_remove = {caliper_env::kAgentTestScript, "ANTHROPIC_API_KEY", caliper_env::kModelApiKey, "OPENAI_API_KEY"};
    acp::RunLimits lim;
    lim.timeout_ms = 150000;
    const auto run = acp::run_process(o, lim);
    INFO("stderr tail: " << run.err.substr(run.err.size() > 6000 ? run.err.size() - 6000 : 0));
    REQUIRE(run.error.ok());
    if (!metal(run.err)) {
        std::printf("caliper_agent_settings_app skipped: no Metal device\n");
        return;
    }
    CHECK(run.status.success());
    const size_t unavailable = run.err.find("[ui] the surface is unavailable");
    const size_t chosen = run.err.find("[ui] settings preset ollama");
    const size_t closed = run.err.find("[ui] the surface is idle", chosen == std::string::npos ? 0 : chosen);
    const size_t prompt = run.err.find("[ui] the surface is prompt");
    CHECK(unavailable != std::string::npos);
    CHECK(chosen != std::string::npos);
    CHECK(closed != std::string::npos);
    CHECK(prompt != std::string::npos);
    CHECK(unavailable < chosen);
    CHECK(chosen < closed);
    CHECK(closed < prompt);
    CHECK(run.err.find("[ui] 1 file api-agent-*") != std::string::npos);
    CHECK(run.err.find("[ui] done") != std::string::npos);
    // The settings hold the last choice, and never a key.
    const std::string saved = read_text(data + "/widget-agent.json");
    CHECK(saved.find("other-model") != std::string::npos);
    CHECK(saved.find("sk-") == std::string::npos);
}

#endif
