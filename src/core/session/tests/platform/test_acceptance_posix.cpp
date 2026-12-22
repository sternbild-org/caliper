#include "core/session/tests/acceptance_fixture.h"
#include "core/session/tests/platform/http_fixture_posix.h"
#include <csignal>
#include <future>
#include <set>
#include <sys/stat.h>

namespace {

// Reads one line of the host's standard output.
std::string read_line(acp::Process& p, std::string& pending, int timeout_ms) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(caliper_test::scaled_wait(timeout_ms));
    for (;;) {
        const auto eol = pending.find('\n');
        if (eol != std::string::npos) {
            std::string line = pending.substr(0, eol);
            pending.erase(0, eol + 1);
            return line;
        }
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        if (left.count() <= 0) return {};
        char buf[4096];
        std::size_t got = 0;
        const acp::IoStatus st = p.read_stdout(buf, sizeof buf, &got, static_cast<int>(left.count()));
        if (st == acp::IoStatus::ok) pending.append(buf, got);
        else if (st != acp::IoStatus::timeout) return {};
    }
}

struct Host {
    std::unique_ptr<acp::Process> process;
    std::string api_file;
    std::string pending;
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
        for (int i = 0; i < 400 && !fs::exists(api_file); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(25));
        REQUIRE(fs::exists(api_file));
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
            args = {{"job", id}, {"cursor", page.at("cursor")}, {"follow", true}};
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
        const auto announced = json::parse(read_line(*process, pending, 20000));
        CHECK(announced["name"] == name);
        CHECK(announced["origin"] == "mcp");
        REQUIRE(announced["approval"] == env["error"]["approval"]);
        const auto snapshot = ok_call("events.wait", {{"snapshot", true}, {"kinds", {"approval"}}});
        const std::string text = decision + " " + announced["approval"].get<std::string>() + "\n";
        CHECK(process->write_stdin_all(text.data(), text.size(), 5000) == acp::IoStatus::ok);
        const auto page = ok_call("events.wait", {{"cursor", snapshot["cursor"]}, {"kinds", {"approval"}}, {"follow", true}});
        REQUIRE(page["events"].size() == 1);
        CHECK(page["events"][0]["approval"] == announced["approval"]);
        return follow(ok_call("approval.result", {{"approval", announced["approval"]}}).at("response"));
    }
};

}  // namespace

TEST_CASE("a host killed during a checkpoint restores the last complete document and step") {
    const std::string root = fresh_dir("checkpoint-kill");
    const std::string ws = root + "/workspace";
    const std::string manifest = ws + "/session/state.json";
    const std::string barrier = root + "/before-rename";
    std::string checkpoint;
    {
        Host host(ws, root + "/api", barrier);
        host.ok_call("blueprint.new", {{"title", "Checkpoint"}});
        auto wait_for = [](auto ready) {
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(caliper_test::scaled_wait(20));  // hang guard
            while (!ready()) {
                if (std::chrono::steady_clock::now() >= end) return false;
                std::this_thread::yield();
            }
            return true;
        };
        REQUIRE(wait_for([&] { return fs::exists(manifest); }));
        checkpoint = read_text(manifest);
        REQUIRE(json::parse(checkpoint).at("undo").size() == 1);
        write_text(barrier, "armed");
        host.ok_call("source.add", {{"id", "rows"}, {"sql", "SELECT 1"}});
        REQUIRE(wait_for([&] { return fs::exists(barrier + ".ready"); }));
        host.ok_call("source.add", {{"id", "other"}, {"sql", "SELECT 2"}});
        CHECK(read_text(manifest) == checkpoint);
        REQUIRE(::kill(static_cast<pid_t>(host.process->pid()), SIGKILL) == 0);
        acp::ExitStatus status;
        REQUIRE(host.process->wait_for(20000, &status));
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
        const acp::ExitStatus status = host.process->terminate(10000);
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
