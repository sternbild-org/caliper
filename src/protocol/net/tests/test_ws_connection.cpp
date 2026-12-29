// A local close during the upgrade keeps the first decision and reports it once.
#include "protocol/net/ws_connection.h"

#include <doctest/doctest.h>

#include <vector>

TEST_CASE("a WebSocket connection reports only the first close during the upgrade") {
    using namespace caliper_net;
    Options options;
    Conn conn(1, sockets::invalid_socket, Conn::Role::Client, options);
    conn.client_start(true, WsUrl{"localhost", 80, "/", {}, "/"}, {}, {});
    std::vector<Event> events;
    conn.close(kCloseGoingAway, "shutdown", false, events);
    conn.abort(kCloseNormal, "done", {}, events);

    REQUIRE(events.size() == 1);
    const auto& event = events.front();
    CHECK(event.type == Event::Type::Closed);
    CHECK(event.conn == conn.id());
    REQUIRE(event.requested.has_value());
    CHECK(event.requested->code == kCloseGoingAway);
    CHECK(event.requested->reason == "shutdown");
    CHECK(event.delivery == Delivery::Lost);
}
