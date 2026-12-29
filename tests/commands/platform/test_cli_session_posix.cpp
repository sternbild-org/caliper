#include "commands/cli_support.h"
#include "agent/mcp/tests/fake_http.h"
#include "core/session/command_server.h"
#include "core/session/session.h"
#include "support/builder/format_checks.h"

TEST_CASE("cli: session verbs wait for approval and job events on the command server") {
    using namespace caliper_builder;
    TempDir t("command-client");
    auto ctx = context(t);
    auto opened = Session::open(caliper_test::format_checks, t.str("workspace"));
    REQUIRE_FALSE(opened.error);
    auto& session = *opened.session;
    CommandServerOptions options;
    options.token = generate_session_token();
    CommandServer server(session, options);
    REQUIRE_FALSE(server.start());
    REQUIRE_FALSE(write_api_file(t.path.string(), server.port(), options.token, &ctx.api_file, true));
    session.queue().start_headless([&] {
        for (const auto& pending : session.registry().pending_approvals())
            session.queue().approve(pending.approval);
    });
    const auto create = run({"blueprint", "new", "--title", "CLI document", "--no-layout_locked"}, ctx);
    INFO(create.err);
    REQUIRE(create.code == 0);
    const auto edit = run({"source", "add", "--id", "one", "--sql", "SELECT 1 AS one"}, ctx);
    INFO(edit.err);
    REQUIRE(edit.code == 0);
    CHECK(edit.err.find("Waiting for approval") != std::string::npos);
    CHECK(nlohmann::json::parse(create.out).contains("text"));
    const auto receipt = run({"instrument", "list", "--include_occupied", "--async"}, ctx);
    INFO(receipt.err);
    REQUIRE(receipt.code == 0);
    CHECK(nlohmann::json::parse(receipt.out).contains("job"));
    const auto list = run({"instrument", "list", "--input-json", "{}"}, ctx);
    INFO(list.err);
    REQUIRE(list.code == 0);
    CHECK(nlohmann::json::parse(list.out).contains("instruments"));
    const auto refused = run({"data", "query", "--sql", "SELECT * FROM no_such_table"}, ctx);
    CHECK(refused.code == 1);
    CHECK(refused.out.empty());
    CHECK(refused.err.find("no_such_table") != std::string::npos);
    server.stop();
    options.origin = CommandOrigin::api;
    options.token = generate_session_token();
    CommandServer owner(session, options);
    REQUIRE_FALSE(owner.start());
    // Discovery still supplies the agent token. Only the explicit token works here.
    REQUIRE_FALSE(write_api_file(t.path.string(), owner.port(), generate_session_token(), &ctx.api_file, true));
    const auto file = t.str("session-token");
    std::ofstream(file) << options.token << '\n';
    fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write);
    ctx.api_token_env = options.token.c_str();
    CHECK(run({"review", "status"}, ctx).code == 0);
    ctx.api_token_env = "invalid";
    CHECK(run({"review", "status"}, ctx).code == 1);
    const auto direct = run({"review", "status", "--api-token-file", file.c_str()}, ctx);
    INFO(direct.err);
    REQUIRE(direct.code == 0);
    CHECK(direct.out.find(options.token) == std::string::npos);
    session.queue().shutdown(End(EndReason::shutdown, "The test closed the queue."));
    owner.stop();
}

TEST_CASE("cli: a session verb takes its answer from the stated end of the job") {
    using caliper_builder::mcp::test::FakeConnection;
    using caliper_builder::mcp::test::FakeHttpServer;
    using caliper_builder::mcp::test::FakeRequest;
    using nlohmann::json;
    TempDir t("command-end");
    auto ctx = context(t);

    // Each wait gives the arguments that the verb must send, and the events or the lost count of the answer.
    struct Wait { json args; json events; int lost = 0; };
    const json snapshot = {{"job", 7}, {"snapshot", true}};
    const std::string session = "0123456789abcdef0123456789abcdef";
    const json follow = {{"job", 7}, {"cursor", 12}, {"session", session}, {"follow", true}};
    std::vector<Wait> waits;
    std::vector<json> asked;
    FakeHttpServer app;
    REQUIRE(app.start([&](const FakeRequest& request, FakeConnection& connection) {
        json result = {{"job", 7}};
        if (request.target == "/v0/commands/events.wait") {
            asked.push_back(json::parse(request.body));
            if (asked.size() > waits.size()) return;  // No answer: the count below reports the extra read.
            const auto& wait = waits[asked.size() - 1];
            result = {{"events", wait.events}, {"cursor", 12}, {"session", session},
                      {"lost", wait.lost}, {"more", false}};
        }
        connection.write(caliper_builder::mcp::test::http_response(200, "application/json",
            json{{"id", "api-1"}, {"ok", true}, {"result", result}}.dump()));
    }));
    const std::string token = caliper_builder::generate_session_token();
    REQUIRE_FALSE(caliper_builder::write_api_file(t.path.string(), app.port(), token, &ctx.api_file));
    const auto query = [&](std::vector<Wait> script) {
        waits = std::move(script);
        asked.clear();
        const auto out = run({"data", "query", "--sql", "SELECT 1"}, ctx);
        REQUIRE(asked.size() == waits.size());
        for (std::size_t i = 0; i < waits.size(); ++i) CHECK(asked[i] == waits[i].args);
        return out;
    };
    const auto event = [](const char* state, const char* end, json answer = json::object()) {
        answer.update({{"kind", "job"}, {"job", 7}, {"state", state}, {"end", end}});
        return json::array({answer});
    };

    const auto done = query({{snapshot, event("started", "")}, {follow, event("done", "normal", {{"result", {{"rows", 1}}}})}});
    CHECK(done.code == 0);
    CHECK(json::parse(done.out) == json{{"rows", 1}});

    const auto failed = query({{snapshot, event("failed", "error", {{"code", "data.query_failed"}, {"reason", "No such table."}})}});
    CHECK(failed.code == 1);
    CHECK(failed.err == "data.query_failed No such table.\n");

    // Another connection reads the end without the private answer.
    CHECK(query({{snapshot, event("cancelled", "shutdown")}}).err == "command.failed The end reason of the job is shutdown.\n");
    CHECK(query({{snapshot, event("done", "normal")}}).err == "command.failed The job result is unavailable.\n");

    const std::string left_tray = "command.failed The job left the tray before its result arrived.\n";
    CHECK(query({{snapshot, event("started", "")}, {follow, event("removed", "")}}).err == left_tray);
    // The ring dropped events, and the new snapshot has no such job.
    CHECK(query({{snapshot, event("started", "")}, {follow, json::array(), 3}, {snapshot, json::array()}}).err == left_tray);
}
