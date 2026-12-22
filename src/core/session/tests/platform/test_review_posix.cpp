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
        const json reply = post(name, args, "mcp");
        REQUIRE(reply["error"]["code"] == "command.needs_approval");
        const json line = json::parse(read_line(*host, pending, 20000), nullptr, false);
        REQUIRE(line.is_object());
        CHECK(line["name"] == name);
        CHECK(line["origin"] == "mcp");
        CHECK_FALSE(line.contains("decided"));
        REQUIRE(line["review"].is_object());
        CHECK(line["review"]["diff"].get<std::string>().find("+id = \"" + args["id"].get<std::string>() + "\"") !=
              std::string::npos);
        const auto line_cursor = post("events.wait", {{"snapshot", true}, {"kinds", {"approval"}}}, "mcp")
                                     .at("result").at("cursor");
        const std::string answer = decision + " " + line["approval"].get<std::string>() + "\n";
        CHECK(host->write_stdin_all(answer.data(), answer.size(), 5000) == acp::IoStatus::ok);
        CHECK(reply["error"]["approval"] == line["approval"]);
        const json page = post("events.wait", {{"cursor", line_cursor}, {"kinds", {"approval"}}, {"follow", true}}, "mcp");
        const auto& events = page.at("result").at("events");
        REQUIRE(events.size() == 1);
        CHECK(events.front()["approval"] == line["approval"]);
        CHECK(events.front()["state"] == (decision == "allow" ? "allowed" : "denied"));
    };
    CHECK(post("blueprint.new", json::object(), "mcp")["ok"] == true);  // replaces the document; no diff to review
    call_and_decide("source.add", {{"id", "one"}, {"sql", "SELECT 1 AS one"}}, "allow");
    call_and_decide("source.add", {{"id", "two"}, {"sql", "SELECT 2 AS two"}}, "deny");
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
