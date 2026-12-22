#include "core/session/tests/review_fixture.h"
#include "core/session/tests/platform/http_fixture_posix.h"
namespace {
// Reads one line of a child's standard output.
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
}
TEST_CASE("the stand-in's server holds a reviewed call until it is approved, denied or timed out") {
    const std::string ws = fresh_dir("review-http") + "/workspace";
    auto s = open_session(ws);
    ok(*s, "blueprint.new");
    // One session behind a server for each origin a token can have; the
    // decisions are made when the call is parked, and only the "late" server
    // has a short wait, for the call that nobody decides.
    std::map<std::string, std::unique_ptr<CommandServer>> servers;
    std::map<std::string, std::string> tokens;
    auto serve = [&](const std::string& key, CommandOrigin origin, std::chrono::milliseconds wait) {
        CommandServerOptions options;
        options.token = generate_session_token();
        options.origin = origin;
        options.approval_wait = wait;
        tokens[key] = options.token;
        servers[key] = std::make_unique<CommandServer>(s->queue(), options);
        REQUIRE(servers[key]->start().ok());
    };
    serve("agent", CommandOrigin::agent, std::chrono::milliseconds(120000));
    serve("mcp", CommandOrigin::mcp, std::chrono::milliseconds(120000));
    serve("late", CommandOrigin::agent, std::chrono::milliseconds(1500));
    serve("api", CommandOrigin::api, std::chrono::milliseconds(120000));
    std::atomic<bool> stop{false};
    std::thread drainer([&] {
        while (!stop.load()) {
            s->queue().drain();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });
    auto post = [&](const std::string& key, const std::string& name, const json& args) {
        return http(servers[key]->port(), "POST", "/v0/commands/" + name, tokens[key], args.dump(),
                    {"X-Caliper-Group: turn-9"})
            .json_body();
    };
    // Waits for the call to be parked and decides it as the app's UI does.
    auto decide_when_pending = [&](bool allow) {
        for (int i = 0; i < 4000; ++i) {
            const auto pending = s->registry().pending_approvals();
            if (!pending.empty()) {
                CHECK(pending[0].review.is_object());
                if (allow) s->queue().approve(pending[0].approval);
                else s->queue().deny(pending[0].approval);
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        FAIL("no call was parked");
    };
    const std::size_t lines = read_journal(ws + "/journal/commands.jsonl").events.size();

    json reply;
    std::thread approver([&] { decide_when_pending(true); });
    reply = post("agent", "source.add", {{"id", "one"}, {"sql", "SELECT 1 AS one"}});
    approver.join();
    CHECK(reply["ok"] == true);
    CHECK(reply["result"]["applied"] == true);
    CHECK(s->open_blueprint()->blueprint.sources.size() == 1);

    std::thread denier([&] { decide_when_pending(false); });
    reply = post("mcp", "source.add", {{"id", "two"}, {"sql", "SELECT 2 AS two"}});
    denier.join();
    CHECK(reply["error"]["code"] == "command.denied");

    // Nobody decides: withdrawn after the wait, and journaled like a denial.
    reply = post("late", "source.add", {{"id", "three"}, {"sql", "SELECT 3 AS three"}});
    CHECK(reply["error"]["code"] == "command.approval_timeout");
    CHECK(s->registry().pending_approvals().empty());
    CHECK(s->open_blueprint()->blueprint.sources.size() == 1);

    // A program gets the approval id at once; a dry run is answered at once.
    reply = post("api", "source.add", {{"id", "four"}, {"sql", "SELECT 4 AS four"}});
    CHECK(reply["ok"] == true);  // review is off for api by default
    s->set_review(CommandOrigin::api, true);
    reply = post("api", "source.add", {{"id", "five"}, {"sql", "SELECT 5 AS five"}});
    CHECK(reply["error"]["code"] == "command.needs_approval");
    CHECK(reply["error"]["approval"].is_string());
    reply = post("agent", "source.add", {{"id", "six"}, {"sql", "SELECT 6 AS six"}, {"dry_run", true}});
    CHECK(reply["result"]["applied"] == false);

    const JournalRead read = read_journal(ws + "/journal/commands.jsonl");
    REQUIRE(read.events.size() == lines + 4);  // approved, denied, timed out, the api's add
    CHECK(read.events[lines].ok);
    CHECK(read.events[lines].origin == CommandOrigin::agent);
    CHECK(read.events[lines + 1].error == "command.denied");
    CHECK(read.events[lines + 1].origin == CommandOrigin::mcp);
    CHECK(read.events[lines + 2].error == "command.approval_timeout");
    CHECK(read.events[lines + 2].group == "turn-9");
    CHECK(read.events[lines + 3].origin == CommandOrigin::api);
    s->queue().shutdown();
    for (auto& server : servers) server.second->stop();
    stop.store(true);
    drainer.join();
}

TEST_CASE("the stand-in host reviews the origins --review names and prints each approval with its diff") {
    const std::string root = fresh_dir("review-host");
    const std::string ws = root + "/workspace";
    acp::SpawnOptions so;
    so.argv = {CALIPER_BUILDER_HOST_EXE, "--workspace", ws, "--api-dir", root + "/api", "--approve", "ask", "--review",
               "mcp"};
    Error e;
    std::unique_ptr<acp::Process> host = acp::Process::spawn(so, &e);
    REQUIRE_MESSAGE(host, e.message);
    const std::string api_file = root + "/api/api.json";
    for (int i = 0; i < 400 && !fs::exists(api_file); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(25));
    REQUIRE(fs::exists(api_file));
    const json api = json::parse(read_text(api_file));
    const int port = api["port"].get<int>();
    const std::string token = api["token"].get<std::string>();
    auto post = [&](const std::string& name, const json& args, const std::string& origin) {
        return http(port, "POST", "/v0/commands/" + name, token, args.dump(), {"X-Caliper-Origin: " + origin}, 30000)
            .json_body();
    };
    std::string pending;
    auto call_and_decide = [&](const std::string& name, const json& args, const std::string& decision) {
        json reply;
        std::thread caller([&] { reply = post(name, args, "mcp"); });
        const json line = json::parse(read_line(*host, pending, 20000), nullptr, false);
        REQUIRE(line.is_object());
        CHECK(line["name"] == name);
        CHECK(line["origin"] == "mcp");
        CHECK_FALSE(line.contains("decided"));
        REQUIRE(line["review"].is_object());
        CHECK(line["review"]["diff"].get<std::string>().find("+id = \"" + args["id"].get<std::string>() + "\"") !=
              std::string::npos);
        const std::string answer = decision + " " + line["approval"].get<std::string>() + "\n";
        CHECK(host->write_stdin_all(answer.data(), answer.size(), 5000) == acp::IoStatus::ok);
        caller.join();
        return reply;
    };
    CHECK(post("blueprint.new", json::object(), "mcp")["ok"] == true);  // replaces the document; no diff to review
    CHECK(call_and_decide("source.add", {{"id", "one"}, {"sql", "SELECT 1 AS one"}}, "allow")["ok"] == true);
    CHECK(call_and_decide("source.add", {{"id", "two"}, {"sql", "SELECT 2 AS two"}}, "deny")["error"]["code"] ==
          "command.denied");
    CHECK(post("review.status", json::object(), "mcp")["result"]["blueprint_edits"] == true);
    // The token is for mcp: a request cannot become agent or api.
    CHECK(http(port, "POST", "/v0/commands/blueprint.get", token, "{}", {"X-Caliper-Origin: agent"}).status == 400);
    CHECK(http(port, "POST", "/v0/commands/blueprint.get", token, "{}", {"X-Caliper-Origin: api"}).status == 400);
    const acp::ExitStatus status = host->terminate(10000);
    CHECK(status.exited);
    CHECK(status.code == 0);

    // A host whose token is for the agent origin, which --review does not
    // name: the agent's edit runs at once, and its journal line says agent.
    {
        const std::string root2 = fresh_dir("review-host-agent");
        acp::SpawnOptions as_agent;
        as_agent.argv = {CALIPER_BUILDER_HOST_EXE, "--workspace", root2 + "/workspace", "--api-dir", root2 + "/api",
                         "--origin", "agent", "--approve", "ask", "--review", "mcp"};
        std::unique_ptr<acp::Process> agent_host = acp::Process::spawn(as_agent, &e);
        REQUIRE_MESSAGE(agent_host, e.message);
        const std::string api2 = root2 + "/api/api.json";
        for (int i = 0; i < 400 && !fs::exists(api2); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(25));
        REQUIRE(fs::exists(api2));
        const json a2 = json::parse(read_text(api2));
        auto post2 = [&](const std::string& name, const json& args) {
            return http(a2["port"].get<int>(), "POST", "/v0/commands/" + name, a2["token"].get<std::string>(),
                        args.dump(), {}, 30000)
                .json_body();
        };
        CHECK(post2("blueprint.new", json::object())["ok"] == true);
        CHECK(post2("source.add", {{"id", "three"}, {"sql", "SELECT 3 AS three"}})["ok"] == true);
        CHECK(post2("review.status", json::object())["result"]["origin"] == "agent");
        CHECK(post2("review.status", json::object())["result"]["blueprint_edits"] == false);
        CHECK(agent_host->terminate(10000).code == 0);
        CHECK(read_journal(root2 + "/workspace/journal/commands.jsonl").events.back().origin == CommandOrigin::agent);
    }

    // Unknown origins are refused at start, for --review and for --origin.
    for (const std::vector<std::string>& extra :
         {std::vector<std::string>{"--review", "mcp,robot"}, std::vector<std::string>{"--origin", "ui"}}) {
        acp::SpawnOptions bad;
        bad.argv = {CALIPER_BUILDER_HOST_EXE, "--workspace", ws, "--api-dir", root + "/api"};
        bad.argv.insert(bad.argv.end(), extra.begin(), extra.end());
        std::unique_ptr<acp::Process> refused = acp::Process::spawn(bad, &e);
        REQUIRE(refused);
        acp::ExitStatus refused_status;
        CHECK(refused->wait_for(10000, &refused_status));
        CHECK(refused_status.code == 2);
    }
}
