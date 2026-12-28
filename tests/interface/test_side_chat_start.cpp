// The start of the side chat's agent in the hidden app, when the app cannot write the API file of the
// agent. The conversation names the cause, and the side chat keeps no Caliper API that it started for
// an agent that does not run. The next message starts the agent when the folder takes files again.
// POSIX only. Without a GPU device the cases say that they are skipped.
#include "protocol/env_gen.h"
#include "../support/api_start.h"
#include "../support/app_renderer.h"
#include "../support/blueprint_app.h"

#include <core/platform/subprocess.h>
#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

const std::string kStarted = "[chat] Caliper API started on 127.0.0.1:";
const std::string kStopped = "[chat] Caliper API stopped on 127.0.0.1:";

struct Refused {
    fs::path root;
    caliper_builder::acp::RunResult run;
    json notice;   // the FAILED row of the conversation
    bool drew = false;
};

// Sends one message while a file stands in the place of the app-data folder, and one message after the
// folder is back. No file can have a name below a file. This also holds for the root user.
Refused refused_start(const std::string& name, bool with_api) {
    Refused out;
    const fs::path dir = fs::path(CALIPER_BLUEPRINT_TEST_TMP) / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    for (const char* folder : {"ws", "data", "apps"}) fs::create_directories(dir / folder);
    const fs::path root = out.root = fs::canonical(dir);
    const fs::path data = root / "data", away = root / "data-away";
    std::ofstream(data / "side-chat.json")
        << json{{"agent", "custom"}, {"custom_name", "Stub agent"}, {"open", true},
                {"custom_command", "'" + std::string(CALIPER_CHAT_STUB_AGENT) + "'"}};
    {
        std::ofstream build(root / "build.jsonl");
        for (const auto& row : json::array({{{"name", "blueprint.new"}, {"args", {{"title", "Side chat"}}}},
                                            {{"name", "instrument.save"}, {"args", {{"id", "side-chat"}}}},
                                            {{"name", "instrument.open"}, {"args", {{"id", "side-chat"}}}}}))
            build << row.dump() << "\n";
    }
    caliper_builder::acp::SpawnOptions o;
    o.argv = {caliper_test::app_executable(), "--hidden", "--workspace", (root / "ws").string()};
    if (with_api) o.argv = caliper_test::with_api(root, o.argv);
    o.env = {{caliper_env::kDataDir, data.string()},
             {caliper_env::kUserInstrumentsDir, (root / "apps").string()},
             {caliper_env::kAgentOffline, "1"},
             {caliper_env::kCommandScript, (root / "build.jsonl").string()},
             {caliper_env::kTestBlueprintUi,
              "patience event; tab side-chat; press chat:input; type hello; wait-file " + (root / "refuses").string() +
                  "; key enter; chat until failed; chat get " + (root / "chat.json").string() + "; wait-file " +
                  (root / "takes").string() + "; press chat:input; type hello; key enter; chat until ready; quit"}};
    o.env_remove = {caliper_env::kApi, caliper_env::kExitAfter, "ANTHROPIC_API_KEY", "OPENAI_API_KEY"};
    caliper_test::BlueprintApp app(o);
    if (app.until("[ui] typed hello")) {
        fs::rename(data, away);
        std::ofstream(data) << "a file\n";
        std::ofstream(root / "refuses") << "1";
        if (app.until("[ui] chat get: ")) {
            fs::remove(data);
            fs::rename(away, data);
            std::ofstream(root / "takes") << "1";
        }
    }
    out.run = app.finish();
    INFO(out.run.err);
    REQUIRE(out.run.error.ok());
    if (!caliper_test::app_renderer_ready(out.run.err, out.run.status.code)) return out;
    REQUIRE(out.run.status.success());
    out.drew = true;
    json read;
    std::ifstream(root / "chat.json") >> read;
    for (const json& item : read.at("items"))
        if (item.value("kind", "") == "notice" && item.value("text", "") == "FAILED") out.notice = item;
    return out;
}

void check_cause(const Refused& start) {
    INFO(start.notice.dump());
    REQUIRE(start.notice.is_object());
    CHECK(start.notice.value("detail", "") == "chat.no_api_file");
    REQUIRE(start.notice.at("lines").size() == 1);
    const std::string line = start.notice["lines"][0];
    CHECK(line.rfind("The app cannot make the API file of the agent: cannot write " + start.root.string() +
                     "/data/api-agent-", 0) == 0);
}

}  // namespace

TEST_CASE("chat app: a message names the API file that the app cannot write, and the next one starts the agent" *
          doctest::test_suite("app")) {
    if (!caliper_test::app_executable()) return;
    const Refused start = refused_start("chat-no-api-file", true);
    if (!start.drew) return;
    check_cause(start);
    // The person started this server with --api. The side chat leaves it alone.
    CHECK(start.run.out.find("[api] Caliper API on ") != std::string::npos);
    CHECK(start.run.err.find(kStarted) == std::string::npos);
    CHECK(start.run.err.find(kStopped) == std::string::npos);
}

TEST_CASE("chat app: the side chat stops the Caliper API that it started when its agent does not start" *
          doctest::test_suite("app")) {
    if (!caliper_test::app_executable()) return;
    const Refused start = refused_start("chat-no-api-file-own-api", false);
    if (!start.drew) return;
    check_cause(start);
    INFO(start.run.err);
    const auto failed = start.run.err.find("[ui] the chat is failed");
    const auto started = start.run.err.find(kStarted), stopped = start.run.err.find(kStopped);
    REQUIRE(started != std::string::npos);
    REQUIRE(failed != std::string::npos);
    CHECK(started < stopped);
    CHECK(stopped < failed);
    CHECK(start.run.err.find(kStarted, failed) != std::string::npos);   // the next message starts it again
}
