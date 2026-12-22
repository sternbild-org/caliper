#include "core/session/tests/preview_fixture.h"
#include "core/session/platform/tests/http_fixture_posix.h"
TEST_CASE("the stand-in's server sends a call's edits to the preview its X-Caliper-Preview header names") {
    const std::string ws = fresh_dir("preview-http") + "/workspace";
    auto s = open_session(ws);
    ok(*s, "blueprint.new");
    ok(*s, "preview.begin", {{"id", "widget-7"}});
    CommandServerOptions options;
    options.token = generate_session_token();
    options.origin = CommandOrigin::agent;  // the token is the agent's
    CommandServer server(s->queue(), options);
    REQUIRE(server.start().ok());
    std::atomic<bool> stop{false};
    std::thread drainer([&] {
        while (!stop.load()) {
            s->queue().drain();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });
    const int port = server.port();
    auto post = [&](const std::string& name, const json& args, std::vector<std::string> extra) {
        extra.push_back("X-Caliper-Origin: agent");
        return http(port, "POST", "/v0/commands/" + name, options.token, args.dump(), extra).json_body();
    };
    const json added = post("source.add", {{"id", "one"}, {"sql", "SELECT 1 AS one"}}, {"X-Caliper-Preview: widget-7"});
    CHECK(added["ok"] == true);
    CHECK(added["result"]["applied"] == true);
    CHECK(s->open_blueprint()->blueprint.sources.empty());
    CHECK(post("blueprint.get", json::object(), {"X-Caliper-Preview: widget-7"})["result"]["json"]["source"].size() == 1);
    CHECK(post("preview.commit", {{"id", "widget-7"}}, {})["error"]["code"] == "preview.not_allowed");
    CHECK(post("blueprint.get", json::object(), {"X-Caliper-Preview: bad id"})["error"]["code"] ==
          "command.invalid_invocation");
    const std::string twice = "POST /v0/commands/blueprint.get HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
                              "\r\nAuthorization: Bearer " + options.token +
                              "\r\nX-Caliper-Preview: a\r\nX-Caliper-Preview: b\r\nContent-Type: "
                              "application/json\r\nContent-Length: 2\r\n\r\n{}";
    CHECK(http_raw(port, twice).status == 400);
    ok(*s, "preview.commit", {{"id", "widget-7"}}, kUi);
    CHECK(s->open_blueprint()->blueprint.sources.size() == 1);
    s->queue().shutdown();
    server.stop();
    stop.store(true);
    drainer.join();
}
