// Input on the frame thread while the server holds the upgrade request.
// Each case owns a hidden app and its loopback listener. The test thread
// releases the request only after a draw or an end of the attachment.
#include "../support/api_start.h"
#include "../support/app_renderer.h"
#include "../support/net_hub.h"
#include "../support/platform/test_proc_posix.h"
#include "../support/test_temp.h"

#include <fstream>

namespace {

struct SilentStream {
    const std::filesystem::path dir = caliper_test::unique_temp_path("stream-attach");
    caliper_net::Server server;
    Proc app;
    caliper_net::ConnId connection = 0;

    ~SilentStream() {
        if (app.stop()) app.wait();
        std::filesystem::remove_all(dir);
    }

    bool start(const std::string& previous = {}) {
        const auto* exe = caliper_test::app_executable();
        if (!exe) return false;
        std::string error;
        REQUIRE_MESSAGE(server.listen(0, &error), error);
        const auto link = "http://127.0.0.1:" + std::to_string(server.port()) + "/?token=" + hub_test::kToken;
        std::filesystem::create_directories(dir / "data");
        std::filesystem::create_directories(dir / "user");
        // The page step reads a complete draw after the server received the request.
        // Thus a draw during startup cannot count as progress during the attach.
        const auto accepted = dir / "accepted";
        std::string script = "patience event;";
        if (!previous.empty())
            script += "page live;press page:home;page landing;setup dismiss;press button:attach-session;press session:link;type " + link +
                      ";press session:attach-link;";
        script += "wait-file " + accepted.string() + ";page landing";
        if (!previous.empty()) script += ";press session:cancel;press command:live;page live";
        REQUIRE(app.start(exe, caliper_test::with_api(dir, {"--hidden", "--url", "-", "--workspace", (dir / "ws").string()}),
            {std::string(caliper_env::kDataDir) + "=" + (dir / "data").string(),
             std::string(caliper_env::kUserInstrumentsDir) + "=" + (dir / "user").string(),
             std::string(caliper_env::kTestBlueprintUi) + "=" + script},
            (previous.empty() ? link : previous) + "\n"));
        if (!app.read_until("[live] attaching to ")) {
            CHECK_FALSE(caliper_test::app_renderer_ready(app.text, app.wait()));
            return false;
        }
        for (;;) {
            for (const auto& event : server.poll(-1)) {
                REQUIRE(event.type == caliper_net::Event::Type::Request);
                REQUIRE(event.request.websocket);
                connection = event.conn;
                server.watch_end(connection);
                REQUIRE(std::ofstream(accepted).good());
                return true;
            }
        }
    }

    void wait_closed() {
        for (;;) {
            for (const auto& event : server.poll(-1))
                if (event.type == caliper_net::Event::Type::Closed && event.conn == connection) return;
        }
    }
};

}  // namespace

TEST_CASE("stream attach: the app draws the same page while the server is silent") {
    SilentStream stream;
    if (!stream.start()) return;
    auto& app = stream.app;
    // Stop at the first confirmed draw or the end of the attach, whichever comes first.
    const std::string draw = "[ui] page landing";
    auto end = [&] {
        return std::min(app.text.find("[live] attached:"), app.text.find("[live] attach failed:"));
    };
    while (app.text.find(draw) == std::string::npos && end() == std::string::npos && !app.eof)
        app.read_some(-1);
    size_t frames = 0;
    for (auto at = app.text.find(draw); at < end(); at = app.text.find(draw, at + draw.size())) ++frames;
    MESSAGE("Confirmed frames during attach = " << frames);
    CHECK(frames > 0);
    stream.server.close(stream.connection);
    REQUIRE(app.stop());
    CHECK(app.wait() == 0);
}

TEST_CASE("stream attach: Cancel closes the pending socket and keeps the earlier attachment") {
    hub_test::HubRunner hub;
    hub_test::World world;
    auto producer = hub_test::producer(world, hub, "previous", 1);
    hub_test::sync(world, *producer);
    SilentStream stream;
    if (!stream.start(hub.url())) return;
    stream.wait_closed();
    auto& app = stream.app;
    REQUIRE(app.read_until("[ui] done"));
    const auto cancel = app.text.find("[ui] pressed session:cancel");
    REQUIRE(cancel != std::string::npos);
    CHECK(app.text.find("[ui] page live", cancel) != std::string::npos);
    CHECK(app.text.find("[live] detached:") == std::string::npos);
    CHECK(app.text.find("[live] attach failed:") == std::string::npos);
    REQUIRE(app.stop());
    CHECK(app.wait() == 0);
}

TEST_CASE("stream attach: the server refusal reaches the app with its original reason") {
    SilentStream stream;
    if (!stream.start()) return;
    REQUIRE(stream.server.reject(stream.connection, 400));
    stream.wait_closed();
    auto& app = stream.app;
    REQUIRE(app.read_until("[live] attach failed:"));
    REQUIRE(app.stop());
    CHECK(app.wait() == 0);
    const auto address = "ws://127.0.0.1:" + std::to_string(stream.server.port()) + CALIPER_NET_PATH;
    CHECK(app.text.find("[live] attach failed: " + address +
                        ": the server refused the upgrade (HTTP 400) at " + address) != std::string::npos);
}
