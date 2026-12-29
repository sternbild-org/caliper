// An idle client can receive a wake signal before it starts to poll.
#include "protocol/net/ws_client.h"

#include <doctest/doctest.h>

TEST_CASE("the wake socket releases an idle poll without a connection event") {
    caliper_net::Client client;
    client.wake();
    const auto events = client.poll(-1);
    CHECK(events.empty());
    CHECK(client.state() == caliper_net::Client::State::Idle);
}
