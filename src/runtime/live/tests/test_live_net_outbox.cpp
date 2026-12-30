// Check the shared request sequence and the order of a batch.
#include "runtime/live/live_net_outbox.h"

#include <doctest/doctest.h>

#include <utility>

using caliper_live::NetOutbox;
using caliper_live::Outgoing;

TEST_CASE("the network receives controls and programs in the order of the frame requests") {
    NetOutbox queue;
    Outgoing control;
    control.kind = Outgoing::Kind::Control;
    control.control.request_id = queue.next_request_id();
    REQUIRE(queue.push(std::move(control)));
    Outgoing program;
    program.kind = Outgoing::Kind::Program;
    program.program.request_id = queue.next_request_id();
    REQUIRE(queue.push(std::move(program)));

    const auto batch = queue.take();
    REQUIRE(batch.size() == 2);
    CHECK(batch[0].kind == Outgoing::Kind::Control);
    CHECK(batch[0].control.request_id == 1);
    CHECK(batch[1].kind == Outgoing::Kind::Program);
    CHECK(batch[1].program.request_id == 2);
    CHECK(queue.take().empty());
}
