#include "core/session/tests/history_refusal_fixture.h"
#include "core/session/tests/platform/http_fixture_posix.h"
TEST_CASE("over the stand-in's server an agent's token neither sees nor runs history.undo and history.redo") {
    auto s = open_session(fresh_dir("history-refusal-http") + "/workspace");
    ok(*s, "blueprint.new");
    std::atomic<bool> stop{false};
    std::thread drainer([&] {
        while (!stop.load()) {
            s->queue().drain();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });
    for (CommandOrigin origin : {CommandOrigin::mcp, CommandOrigin::agent, CommandOrigin::api}) {
        CAPTURE(command_origin_name(origin));
        CommandServerOptions options;
        options.token = generate_session_token();
        options.origin = origin;
        CommandServer server(s->queue(), options);
        REQUIRE(server.start().ok());
        const bool agent = origin != CommandOrigin::api;
        const json table = http(server.port(), "GET", "/v0/commands", options.token).json_body();
        CHECK(lists(table, "history.undo") == !agent);
        CHECK(lists(table, "history.redo") == !agent);
        CHECK(lists(table, "history.list"));
        const HttpReply reply = http(server.port(), "POST", "/v0/commands/history.undo", options.token, "{}");
        INFO("HTTP " << reply.status << ": " << reply.body);
        const json undo = reply.json_body();
        REQUIRE(undo.is_object());
        if (agent) {
            CHECK(undo.at("error").at("code") == "command.not_allowed");
        } else {
            CHECK(undo.at("ok") == true);  // a program's token undoes the blueprint.new
            CHECK_FALSE(s->open_blueprint());
        }
        server.stop();
    }
    s->queue().shutdown();
    stop.store(true);
    drainer.join();
}
