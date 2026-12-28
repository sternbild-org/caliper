// The prompt of an inline chat in the hidden app, when its agent cannot start. The row of the prompt
// names the cause: no provider, no Python environment, no Caliper API or no API file. POSIX only.
// Without a GPU device the cases say that they are skipped.
#include "blueprint_test_workspace.h"
#include "protocol/env_gen.h"
#include "../support/api_start.h"
#include "../support/app_renderer.h"
#include "../support/blueprint_app.h"

#include <core/platform/subprocess.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>

using namespace blueprint_test;

namespace {

std::string saved_workspace(const std::string& root) {
    const auto ws = root + "/ws";
    auto session = dashboard_workspace(ws, root + "/data-files");
    ok(*session, "instrument.save", {{"id", "run42-dashboard"}, {"overwrite", true}});
    session->close();
    std::filesystem::create_directories(root + "/apps");
    return ws;
}

// The hidden app with a scripted provider and a Python environment, up to the prompt that has no agent.
caliper_builder::acp::SpawnOptions prompt_app(const std::string& root, const std::string& then = "quit") {
    caliper_builder::acp::SpawnOptions o;
    o.argv = {caliper_test::app_executable(), "--hidden", "--workspace", saved_workspace(root)};
    o.env = {{caliper_env::kDataDir, root + "/data"},
             {caliper_env::kUserInstrumentsDir, root + "/apps"},
             {caliper_env::kAutolaunch, "local.run42-dashboard"},
             {caliper_env::kAgentOffline, "1"},
             {caliper_env::kAgentPython, "python3"},
             {caliper_env::kAgentTestScript, root + "/script.json"},
             {caliper_env::kTestBlueprintUi, "patience event; tab run42-dashboard; press panel:curves; key cmd+k; "
                                             "until unavailable; " + then}};
    o.env_remove = {caliper_env::kApi, caliper_env::kExitAfter};
    return o;
}

// The app gets no value for this variable, also not from the environment of the test.
void take_away(caliper_builder::acp::SpawnOptions& o, const std::string& name) {
    o.env_remove.push_back(name);
    o.env.erase(std::find_if(o.env.begin(), o.env.end(), [&](const auto& v) { return v.name == name; }));
}

// The start of the line in which the app tells what a prompt without an agent shows.
std::string shown(const std::string& tag) { return "[ui] the surface is unavailable (tag " + tag + ", 0 edits, error "; }

void check_prompt_tag(const caliper_builder::acp::SpawnOptions& o, const std::string& tag) {
    const auto run = caliper_test::BlueprintApp(o).finish();
    INFO(run.err);
    REQUIRE(run.error.ok());
    if (!caliper_test::app_renderer_ready(run.err, run.status.code)) return;
    REQUIRE(run.status.success());
    CHECK(run.err.find(shown(tag)) != std::string::npos);
}

}  // namespace

TEST_CASE("widget app: a prompt without a provider says NO PROVIDER" * doctest::test_suite("app")) {
    if (!caliper_test::app_executable()) return;
    const std::string root = fresh_dir("widget-no-provider");
    auto o = prompt_app(root);
    o.argv = caliper_test::with_api(root, o.argv);
    take_away(o, caliper_env::kAgentTestScript);
    check_prompt_tag(o, "NO PROVIDER");
}

TEST_CASE("widget app: a prompt without a Python environment says NOT SET UP" * doctest::test_suite("app")) {
    if (!caliper_test::app_executable()) return;
    const std::string root = fresh_dir("widget-not-set-up");
    auto o = prompt_app(root);
    o.argv = caliper_test::with_api(root, o.argv);
    take_away(o, caliper_env::kAgentPython);
    check_prompt_tag(o, "NOT SET UP");
}

TEST_CASE("widget app: a prompt without Caliper API says NO CALIPER API" * doctest::test_suite("app")) {
    if (!caliper_test::app_executable()) return;
    check_prompt_tag(prompt_app(fresh_dir("widget-no-api")), "NO CALIPER API");
}

TEST_CASE("widget app: a prompt names the API file that the app cannot write, and the next one can start" *
          doctest::test_suite("app")) {
    namespace fs = std::filesystem;
    if (!caliper_test::app_executable()) return;
    const std::string root = fresh_dir("widget-no-api-file");
    // No file can have a name in a link without a target. This also holds for the root user.
    fs::create_directory_symlink(root + "/target", root + "/data");
    auto o = prompt_app(root, "wait-file " + root + "/writable; key escape; key cmd+k; until prompt; quit");
    o.argv = caliper_test::with_api(root, o.argv);
    caliper_test::BlueprintApp app(o);
    app.until("[ui] the surface is unavailable");
    fs::create_directory(root + "/target");
    std::ofstream(root + "/writable") << "1";
    const auto run = app.finish();
    INFO(run.err);
    REQUIRE(run.error.ok());
    if (!caliper_test::app_renderer_ready(run.err, run.status.code)) return;
    CHECK(run.err.find(shown("NO API FILE") + "chat.no_api_file: cannot write " + root + "/data/api-agent-") != std::string::npos);
    CHECK(run.status.success());
    CHECK(run.out.find("[api] Caliper API on ") != std::string::npos);   // the server runs without the file
    CHECK(run.err.find("[ui] done") != std::string::npos);
}
