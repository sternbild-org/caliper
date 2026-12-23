// A change of model must revoke the old agent's access before the next prompt.
#include "protocol/env_gen.h"

#include "blueprint_test_workspace.h"
#include "support/blueprint_app.h"
#include "support/gpu_skip.h"

#include <core/platform/subprocess.h>

#include <doctest/doctest.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace blueprint_test;
namespace acp = caliper_builder::acp;

#ifndef _WIN32

TEST_CASE("agent settings app: a model change revokes agent access until the next prompt" *
          doctest::test_suite("app")) {
    const char* exe = std::getenv(caliper_env::kTestCaliperExe);
    if (!exe || !*exe) {
        std::printf("caliper_agent_settings_app skipped: needs %s\n", caliper_env::kTestCaliperExe);
        return;
    }
    if (std::string(CALIPER_BUILDER_TEST_PYTHON).empty()) {
        std::printf("caliper_agent_settings_app skipped: inline chat needs CALIPER_BUILDER_TEST_PYTHON\n");
        return;
    }
    if (caliper_test::force_no_gpu())
        CALIPER_SKIP_NO_GPU("no device by request of " << std::string(caliper_env::kTestForceNoGpu));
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
    // Each agent owns an API file. The file must disappear before another
    // prompt can start an agent with the new model.
    const std::string files = "files " + data + " api-agent- ";
    acp::SpawnOptions o;
    o.argv = {exe, "--hidden", "--api", "--api-port", "0", "--workspace", ws};
    o.env = {{caliper_env::kDataDir, data},
             {caliper_env::kUserInstrumentsDir, root + "/apps"},
             {caliper_env::kAutolaunch, "local.run42-dashboard"},
             {caliper_env::kAgentOffline, "1"},
             {caliper_env::kAgentPython, CALIPER_BUILDER_TEST_PYTHON},
             {caliper_env::kTestBlueprintUi,
              "patience event; page blueprint; press panel:curves; key cmd+k; until unavailable; " + files +
              "0; settings preset ollama; until idle; settings model local-model; key cmd+k; until prompt; " + files +
              "1; settings model other-model; until idle; " + files + "0; key cmd+k; until prompt; " + files + "1; quit"}};
    o.env_remove = {caliper_env::kExitAfter, caliper_env::kAgentTestScript, "ANTHROPIC_API_KEY",
                    caliper_env::kModelApiKey, "OPENAI_API_KEY"};
    const auto run = caliper_test::BlueprintApp(o).finish();
    INFO(run.err);
    REQUIRE(run.error.ok());
    if (!caliper_test::app_renderer_ready(run.err, run.status.code)) return;
    REQUIRE(run.status.success());
    CHECK(run.err.find("[ui] done") != std::string::npos);
}

#endif
