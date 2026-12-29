#include "platform/test_proc_posix.h"
#include "core/session/tests/review_fixture.h"
#include "core/session/tests/platform/http_fixture_posix.h"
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
    wait_for_api_file(*host, api_file);
    const json api = json::parse(read_text(api_file));
    const int port = api["port"].get<int>();
    const std::string token = api["token"].get<std::string>();
    auto post = [&](const std::string& name, const json& args, const std::string& origin) {
        return http(port, "POST", "/v0/commands/" + name, token, args.dump(), {"X-Caliper-Origin: " + origin}).json_body();
    };
    auto call_and_decide = [&](const std::string& name, const json& args, const std::string& decision) {
        const json reply = post(name, args, "mcp");
        REQUIRE(reply["error"]["code"] == "command.needs_approval");
        const json line = json::parse(host_line(*host), nullptr, false);
        REQUIRE(line.is_object());
        CHECK(line["name"] == name);
        CHECK(line["origin"] == "mcp");
        CHECK_FALSE(line.contains("decided"));
        REQUIRE(line["review"].is_object());
        CHECK(line["review"]["diff"].get<std::string>().find("+id = \"" + args["id"].get<std::string>() + "\"") !=
              std::string::npos);
        const auto snapshot = post("events.wait", {{"snapshot", true}, {"kinds", {"approval"}}}, "mcp")
                                     .at("result");
        const std::string answer = decision + " " + line["approval"].get<std::string>() + "\n";
        CHECK(host->write_stdin_all(answer.data(), answer.size(), -1) == acp::IoStatus::ok);
        CHECK(reply["error"]["approval"] == line["approval"]);
        const json page = post("events.wait", {{"cursor", snapshot.at("cursor")}, {"session", snapshot.at("session")},
                                              {"kinds", {"approval"}}, {"follow", true}}, "mcp");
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
    const acp::ExitStatus status = caliper_test::end_process(*host);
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
        wait_for_api_file(*agent_host, api2);
        const json a2 = json::parse(read_text(api2));
        auto post2 = [&](const std::string& name, const json& args) {
            return http(a2["port"].get<int>(), "POST", "/v0/commands/" + name, a2["token"].get<std::string>(),
                        args.dump())
                .json_body();
        };
        CHECK(post2("blueprint.new", json::object())["ok"] == true);
        CHECK(post2("source.add", {{"id", "three"}, {"sql", "SELECT 3 AS three"}})["ok"] == true);
        CHECK(post2("review.status", json::object())["result"]["origin"] == "agent");
        CHECK(post2("review.status", json::object())["result"]["blueprint_edits"] == false);
        CHECK(caliper_test::end_process(*agent_host).code == 0);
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
        CHECK(refused->wait_for(-1, &refused_status));
        CHECK(refused_status.code == 2);
    }
}
