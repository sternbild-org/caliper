// A refused upgrade exposes only the public endpoint to the caller and the log.
#include "interface/embed_fixture.h"

#include "caliper/embed.h"
#include "caliper/live.h"
#include "caliper/live_net.h"
#include "protocol/net/hub.h"
#include "protocol/net/ws.h"
#include "protocol/net/ws_server.h"
#include "runtime/live/live_attach.h"

#include <doctest/doctest.h>

#include <atomic>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

TEST_CASE("a refused stream upgrade keeps the query out of the failure and the log" * doctest::test_suite("gpu")) {
    caliper_net::Server server;
    std::string error;
    REQUIRE(server.listen(0, &error));
    const auto endpoint = "ws://127.0.0.1:" + std::to_string(server.port()) + CALIPER_NET_PATH;
    const auto token = caliper_net::random_token();
    const auto session = caliper_net::random_token();
    const auto link = endpoint + "?" CALIPER_NET_TOKEN_PARAM "=" + token + "&session=" + session;

    struct Log {
        std::string expected;
        std::string_view token, session;
        std::atomic<bool> saw_refusal{false}, saw_query{false};
    } log{std::string(caliper_live::kAttachUrlPrefix) + "the server refused the upgrade (HTTP 400) at " + endpoint,
          token, session};
    auto desc = base_desc();
    desc.userdata = &log;
    desc.log_fn = [](void* data, int level, const char* text) {
        auto& log = *static_cast<Log*>(data);
        const std::string_view line(text);
        if (level == 2 && line == log.expected) log.saw_refusal = true;
        if (line.find(log.token) != line.npos || line.find(log.session) != line.npos ||
            line.find("?" CALIPER_NET_TOKEN_PARAM "=") != line.npos || line.find("&session=") != line.npos)
            log.saw_query = true;
    };
    std::unique_ptr<CaliperCore, decltype(&caliper_core_shutdown)> core(caliper_core_create(&desc), caliper_core_shutdown);
    REQUIRE(core);
    auto canvas = offscreen_desc(1, 1);
    if (caliper_test::force_no_gpu() || !caliper_core_attach_canvas(core.get(), nullptr, &canvas))
        CALIPER_SKIP_NO_GPU(caliper_core_last_error(core.get()));

    bool rejected = false;
    std::atomic<bool> stop{false};
    std::thread peer([&] {
        while (!stop) {
            for (const auto& event : server.poll(-1))
                if (event.type == caliper_net::Event::Type::Request) rejected = server.reject(event.conn, 400);
        }
    });
    const int attached = caliper_core_live_attach_url(core.get(), link.c_str());
    stop = true;
    server.wake();
    peer.join();

    REQUIRE(rejected);
    CHECK(attached == 0);
    // Keep the link out of assertion diagnostics even if the product leaks the query.
    const bool public_failure = caliper_core_last_error(core.get()) == log.expected;
    CHECK(public_failure);
    CHECK(log.saw_refusal.load());
    core.reset();
    CHECK_FALSE(log.saw_query.load());
}
