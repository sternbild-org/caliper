// Check program epochs across attachments and the order of unread replies.
#include "runtime/live/live_net_program_mailbox.h"

#include "runtime/live/live_net_source.h"

#include <doctest/doctest.h>

#include <utility>

using caliper_live::NetProgramMailbox;
using caliper_live::ProgramAnswer;

TEST_CASE("a program epoch changes on a new session, reconnection or stream switch") {
    NetProgramMailbox mailbox;
    CHECK_FALSE(mailbox.available());
    mailbox.set_available(true);
    CHECK(mailbox.available());
    CHECK(mailbox.epoch() == 0);
    mailbox.attach("one");
    const auto first = mailbox.epoch();
    CHECK(first != 0);
    mailbox.attach("one");
    CHECK(mailbox.epoch() == first);
    mailbox.renew_on_attach();
    CHECK(mailbox.epoch() == first);
    mailbox.attach("one");
    const auto renewed = mailbox.epoch();
    CHECK(renewed != first);
    mailbox.attach("two");
    CHECK(mailbox.epoch() != renewed);

    NetProgramMailbox other;
    other.attach("two");
    CHECK(other.epoch() != mailbox.epoch());
    CHECK(other.epoch() != first);
}

TEST_CASE("the frame takes unread program answers once in arrival order") {
    NetProgramMailbox mailbox;
    ProgramAnswer first;
    first.request_id = 7;
    mailbox.push(std::move(first));
    ProgramAnswer next;
    next.request_id = 2;
    mailbox.push(std::move(next));

    const auto batch = mailbox.take();
    REQUIRE(batch.size() == 2);
    CHECK(batch[0].request_id == 7);
    CHECK(batch[1].request_id == 2);
    CHECK(mailbox.take().empty());
}
