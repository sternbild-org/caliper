#include "platform/test_proc_posix.h"
#include "core/session/tests/acceptance_fixture.h"
#include "core/session/tests/platform/http_fixture_posix.h"
#include <csignal>
#include <future>
#include <set>
#include <sys/stat.h>

namespace {

struct Host {
    std::unique_ptr<acp::Process> process;
    std::string api_file;
    int port = 0;
    std::string token;
    HeldSocket connection;  // The host answers only the connection that sent a command.

    Host(const std::string& ws, const std::string& api_dir, const std::string& barrier = {}) {
        acp::SpawnOptions so;
        so.argv = {CALIPER_BUILDER_HOST_EXE, "--workspace", ws, "--api-dir", api_dir, "--approve", "ask"};
        if (!barrier.empty()) so.argv.insert(so.argv.end(), {"--test-checkpoint-barrier", barrier});
        Error e;
        process = acp::Process::spawn(so, &e);
        REQUIRE_MESSAGE(process, e.message);
        api_file = api_dir + "/api.json";
        wait_for_api_file(*process, api_file);
        const json api = json::parse(read_text(api_file));
        port = api["port"].get<int>();
        token = api["token"].get<std::string>();
        CHECK(api["url"] == "http://127.0.0.1:" + std::to_string(port) + "/v0");
        CHECK(api["pid"] == process->pid());
        struct stat st;
        REQUIRE(::stat(api_file.c_str(), &st) == 0);
        CHECK((st.st_mode & 0777) == 0600);
        const HttpReply reply = http(port, "GET", "/v0/mcp/connection", token, {}, {}, -1, false, &connection);
        REQUIRE(reply.status == 200);
        token = reply.body;
    }

    json follow(json env) {
        if (!env.value("ok", false) || !env.at("result").contains("job")) return env;
        const auto id = env.at("result").at("job");
        json args{{"job", id}, {"snapshot", true}};
        for (;;) {
            const auto page = ok_call("events.wait", args);
            REQUIRE_FALSE(page.at("events").empty());
            const auto& end = page.at("events").back();
            if (end.at("state") == "done") {
                env["result"] = end.at("result");
                return env;
            }
            if (end.contains("code"))
                return {{"ok", false}, {"error", {{"code", end.at("code")}, {"message", end.at("reason")}}}};
            args = {{"job", id}, {"cursor", page.at("cursor")}, {"session", page.at("session")}, {"follow", true}};
        }
    }

    json call(const std::string& name, const json& args) {
        const HttpReply r = http(port, "POST", "/v0/commands/" + name, token, args.dump(), {"X-Caliper-Origin: mcp"});
        INFO(name << " answered HTTP " << r.status << ": " << r.body);
        REQUIRE(r.status == 200);
        return follow(r.json_body());
    }

    json ok_call(const std::string& name, const json& args) {
        const json env = call(name, args);
        INFO(name << ": " << env.dump());
        REQUIRE(env["ok"] == true);
        return env["result"];
    }

    json call_with_approval(const std::string& name, const json& args, const std::string& decision) {
        const auto env = call(name, args);
        REQUIRE(env["error"]["code"] == "command.needs_approval");
        const auto announced = json::parse(host_line(*process));
        CHECK(announced["name"] == name);
        CHECK(announced["origin"] == "mcp");
        REQUIRE(announced["approval"] == env["error"]["approval"]);
        const auto snapshot = ok_call("events.wait", {{"snapshot", true}, {"kinds", {"approval"}}});
        const std::string text = decision + " " + announced["approval"].get<std::string>() + "\n";
        CHECK(process->write_stdin_all(text.data(), text.size(), -1) == acp::IoStatus::ok);
        const auto page = ok_call("events.wait", {{"cursor", snapshot["cursor"]}, {"session", snapshot["session"]},
                                                  {"kinds", {"approval"}}, {"follow", true}});
        REQUIRE(page["events"].size() == 1);
        CHECK(page["events"][0]["approval"] == announced["approval"]);
        return follow(ok_call("approval.result", {{"approval", announced["approval"]}}).at("response"));
    }
};

}  // namespace

TEST_CASE("events.wait distinguishes two host processes for the same workspace") {
    const auto root = fresh_dir("event-sessions");
    const auto ws = root + "/workspace";
    json page;
    {
        Host first(ws, root + "/first");
        page = first.ok_call("events.wait", {{"snapshot", true}});
        REQUIRE(caliper_test::end_process(*first.process).success());
    }
    Host second(ws, root + "/second");
    const auto reply = second.call("events.wait", {{"session", page.at("session")}, {"cursor", page.at("cursor")},
                                                  {"timeout_s", 0}});
    REQUIRE_FALSE(reply.at("ok").get<bool>());
    CHECK(reply.at("error").at("code") == "events.other_session");
    const auto current = second.ok_call("events.wait", {{"snapshot", true}});
    CHECK(current.at("session") != page.at("session"));
    CHECK(reply.at("error").at("session") == current.at("session"));
    REQUIRE(caliper_test::end_process(*second.process).success());
}

TEST_CASE("a host killed during a checkpoint restores the last complete document and step") {
    const std::string root = fresh_dir("checkpoint-kill");
    const std::string ws = root + "/workspace";
    const std::string manifest = ws + "/session/state.json";
    const std::string barrier = root + "/before-rename";
    std::string checkpoint;
    {
        Host initial(ws, root + "/initial-api");
        initial.ok_call("blueprint.new", {{"title", "Checkpoint"}});
        REQUIRE(caliper_test::end_process(*initial.process).success());
    }
    {
        Host host(ws, root + "/api", barrier);
        checkpoint = read_text(manifest);
        REQUIRE(json::parse(checkpoint).at("undo").size() == 1);
        // The checkpoint barrier writes one line before the writer can rename the manifest.
        REQUIRE(::mkfifo((barrier + ".ready").c_str(), 0600) == 0);
        REQUIRE(::mkfifo((barrier + ".resume").c_str(), 0600) == 0);
        write_text(barrier, "armed");
        host.ok_call("source.add", {{"id", "rows"}, {"sql", "SELECT 1"}});
        REQUIRE(caliper_test::read_line(barrier + ".ready") == "1");
        host.ok_call("source.add", {{"id", "other"}, {"sql", "SELECT 2"}});
        CHECK(read_text(manifest) == checkpoint);
        REQUIRE(::kill(static_cast<pid_t>(host.process->pid()), SIGKILL) == 0);
        acp::ExitStatus status;
        REQUIRE(host.process->wait_for(-1, &status));
        CHECK(status.signal == SIGKILL);
    }
    REQUIRE(read_text(manifest) == checkpoint);
    Host reopened(ws, root + "/new-api");
    const auto document = reopened.ok_call("blueprint.get", json::object());
    CHECK(document.at("open") == true);
    CHECK(document.at("text").get<std::string>().find("SELECT") == std::string::npos);
    CHECK(reopened.ok_call("history.list", json::object()).at("undo").size() == 1);
    for (const auto& blob : fs::directory_iterator(fs::path(ws) / "session" / "blobs"))
        CHECK(checkpoint.find("@" + blob.path().filename().string()) != std::string::npos);
}

TEST_CASE("acceptance over HTTP: the same dashboard through caliper-builder-host from the mcp origin") {
    const std::string root = fresh_dir("acceptance-http");
    const std::string ws = root + "/workspace";
    write_data(ws + "/data");
    write_text(root + "/outside/other.csv", "a\n1\n");
    const blueprint::Blueprint dashboard = parse_fixture("dashboard.blueprint.toml");

    {
        Host host(ws, root + "/api");
        // The MCP token sees exactly the descriptors that the agent can use.
        const json listed = http(host.port, "GET", "/v0/commands", host.token).json_body();
        CHECK(exposure_test::listed_names(listed["commands"]) == exposure_test::agent_commands());
        CHECK(http(host.port, "GET", "/v0/commands", "").status == 401);

        // An agent imports files inside the workspace only.
        const json imported = host.ok_call(
            "data.import",
            {{"paths", {"data/run42_metrics.parquet", "data/attn.safetensors", root + "/outside/other.csv"}}, {"run", false}});
        REQUIRE(imported["loaders"].size() == 2);
        REQUIRE(imported["refused"].size() == 1);
        CHECK(imported["refused"][0]["code"] == "loader.path_refused");

        // Each loader needs its own decision.
        for (const auto& l : imported["loaders"]) {
            const json ran = host.call_with_approval("loader.run", {{"id", l["id"]}}, "allow");
            REQUIRE(ran["ok"] == true);
            CHECK(ran["result"]["outputs"].size() == 1);
        }
        const json denied = host.call_with_approval("loader.delete", {{"id", "attn"}}, "deny");
        CHECK(denied["error"]["code"] == "command.denied");
        CHECK(host.ok_call("catalog.describe", {{"id", "tensor:attn_weights"}})["entry"]["shape"] == json{2, 3, 4, 4});

        // The dashboard, command by command, with a dry run first.
        const auto commands = build_commands(dashboard);
        for (const auto& command : commands) {
            const std::string& name = command.first;
            const json& args = command.second;
            CAPTURE(name);
            if (name == "panel.create") {
                json dry = args;
                dry["dry_run"] = true;
                const json preview = host.ok_call(name, dry);
                CHECK(preview["applied"] == false);
                CHECK(preview["diff"].get<std::string>().find("+[[panel]]") != std::string::npos);
            }
            host.ok_call(name, args);
        }
        // Undo and redo are the person's: an agent's call is refused, and
        // the blueprint stays as the agent built it.
        CHECK(host.call("history.undo", {{"steps", 2}})["error"]["code"] == "command.not_allowed");
        CHECK(host.call("history.redo", {{"steps", 2}})["error"]["code"] == "command.not_allowed");
        const json got = host.ok_call("blueprint.get", json::object());
        CHECK(got["text"] == blueprint::to_toml(dashboard));
        CHECK(got["dirty"] == true);

        // A new instrument is saved without approval; overwriting it waits.
        CHECK(host.ok_call("instrument.save", {{"id", "run42-dashboard"}})["id"] == "run42-dashboard");
        CHECK(host.call("instrument.save", json::object())["error"]["code"] == "instrument.exists");
        // The agent takes a change back with an edit that reverts it.
        host.ok_call("panel.patch", {{"id", "rows"}, {"patch", {{"title", "Metrics"}}}});
        host.ok_call("panel.patch", {{"id", "rows"}, {"patch", {{"title", nullptr}}}});
        const json overwritten = host.call_with_approval("instrument.save", {{"overwrite", true}}, "allow");
        CHECK(overwritten["ok"] == true);

        // SIGTERM stops the host cleanly and removes its API file.
        const acp::ExitStatus status = caliper_test::end_process(*host.process);
        CHECK(status.exited);
        CHECK(status.code == 0);
        CHECK(!fs::exists(host.api_file));
    }
    // The journal names the origin of every command the host ran.
    const JournalRead read = read_journal(ws + "/journal/commands.jsonl");
    // Every command that the host ran, in order, with the refused save. The
    // lookups and the dry runs write no journal line.
    std::vector<std::string> names;
    for (const auto& e : read.events) names.push_back(e.name);
    CHECK(names == std::vector<std::string>{"data.import", "loader.run", "loader.run", "loader.delete", "blueprint.new",
                                            "source.add", "source.add", "panel.create", "panel.create", "panel.create",
                                            "layout.set", "instrument.save", "instrument.save", "panel.patch",
                                            "panel.patch", "instrument.save"});
    bool all_mcp = true;
    for (const auto& e : read.events) all_mcp = all_mcp && e.origin == CommandOrigin::mcp;
    CHECK(all_mcp);

    // The workspace the host left behind holds the same instrument and data.
    {
        auto s = open_session(ws);
        ok(*s, "instrument.open", {{"id", "run42-dashboard"}});
        CHECK(s->open_blueprint()->blueprint == dashboard);
        check_dashboard_data([&](const std::string& id) { return s->resolve(id); });
    }
    const BlueprintReplay replay = replay_blueprint_journal(caliper_test::format_checks, ws);
    REQUIRE_MESSAGE(replay.error.ok(), replay.error.code << ": " << replay.error.message);
    REQUIRE(replay.blueprint);
    CHECK(*replay.blueprint == dashboard);
}
