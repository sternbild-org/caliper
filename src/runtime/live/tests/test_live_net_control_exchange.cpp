// Check permission, point freshness and reply ownership across connections.
#include "runtime/live/live_net_control_exchange.h"

#include "caliper/live_net.h"
#include "compute/live/live_source.h"
#include "protocol/net/json.h"
#include "protocol/net/wire.h"
#include "protocol/net/ws.h"
#include "runtime/live/live_net_outbox.h"

#include <doctest/doctest.h>

#include <deque>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using caliper_live::ControlReply;
using caliper_live::NetControlExchange;
using caliper_live::Outgoing;
using caliper_net::Json;

TEST_CASE("a read-only viewer can read a live trace but cannot pause the run") {
    NetControlExchange exchange;
    const std::vector<std::string> caps{CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_INTERPRETATION};
    NetControlExchange::Session session{false, true, true, false, 1, false, caps};
    exchange.set_available(true);
    caliper_net::wire::Welcome welcome;
    exchange.welcome(welcome);
    Outgoing request;
    bool evaluation = false;
    std::string why;
    const auto read = Json::object_of({{"method", "trace.read"}});
    CHECK_FALSE(exchange.authorize(session, CALIPER_NET_OP_PAUSE, "", {}, request, evaluation, &why));
    CHECK(exchange.authorize(session, CALIPER_NET_OP_INTERPRET, "", read, request, evaluation, &why));
    CHECK(request.connection == session.connection);
    session.ended = true;
    CHECK_FALSE(exchange.authorize(session, CALIPER_NET_OP_INTERPRET, "", read, request, evaluation, &why));

    session.ended = false;
    welcome.control = true;
    exchange.welcome(welcome);
    CHECK(exchange.authorize(session, CALIPER_NET_OP_PAUSE, "", {}, request, evaluation, &why));
    caliper_net::wire::Controls controls;
    controls.control = false;
    exchange.publish(NetControlExchange::parse_controls(controls));
    CHECK_FALSE(exchange.authorize(session, CALIPER_NET_OP_PAUSE, "", {}, request, evaluation, &why));
    CHECK(why == caliper_live::kSessionRefusesControl);
}

TEST_CASE("compact controls inherit intervention points only on the same connection") {
    NetControlExchange exchange;
    caliper_net::wire::Controls message;
    auto points = Json::array();
    points.push("layer");
    message.interventions = Json::object_of({{"points", points}});
    exchange.publish(NetControlExchange::parse_controls(message));
    message.interventions = Json::object();
    exchange.publish(NetControlExchange::parse_controls(message));
    caliper_live::Controls current;
    REQUIRE(exchange.controls(&current));
    REQUIRE(current.interventions.find("points"));
    CHECK(*current.interventions.find("points") == points);
    const auto version = current.version;
    exchange.welcome({});
    exchange.publish(NetControlExchange::parse_controls(message));
    REQUIRE(exchange.controls(&current));
    CHECK(current.version == version + 1);
    REQUIRE(current.interventions.find("points"));
    CHECK(*current.interventions.find("points") == Json::array());
    exchange.forget_controls();
    CHECK_FALSE(exchange.controls(&current));
}

TEST_CASE("a watched evaluation accepts one terminal on its own connection") {
    NetControlExchange exchange;
    const std::vector<std::string> caps{CALIPER_NET_CAP_INTERPRETATION, CALIPER_NET_CAP_EVAL_FULL_OCCLUDE};
    const NetControlExchange::Session session{false, true, true, false, 2, true, caps};
    Outgoing request;
    request.connection = session.connection;
    request.control.request_id = 7;
    request.eval_id = "first";
    REQUIRE(exchange.reserve(session, request, nullptr));
    ControlReply reply;
    reply.request_id = request.control.request_id;
    reply.op = CALIPER_NET_OP_INTERPRET;
    reply.status = CALIPER_NET_STATUS_OK;
    reply.result = Json::object_of({{"eval_id", request.eval_id}});
    exchange.receive(ControlReply(reply), 1);
    CHECK(exchange.take_control_replies().empty());
    auto queued = reply;
    queued.status = CALIPER_NET_STATUS_QUEUED;
    exchange.receive(std::move(queued), session.connection);
    CHECK(exchange.receive(ControlReply(reply), session.connection).success);
    CHECK_FALSE(exchange.receive(std::move(reply), session.connection).success);
    const auto replies = exchange.take_control_replies();
    REQUIRE(replies.size() == 2);
    CHECK_FALSE(replies.front().reserved);
    CHECK(replies.back().reserved);
    CHECK(replies.back().connection == session.connection);
    CHECK(exchange.take_control_replies().empty());
}

TEST_CASE("a new connection resumes unanswered evaluations once ahead of later controls") {
    NetControlExchange exchange;
    Outgoing request;
    request.connection = 1;
    request.control.request_id = 7;
    request.encoded_control = std::make_shared<caliper_net::Bytes>();
    exchange.track(request);
    std::deque<Outgoing> out(1);
    out.back().control.request_id = 8;
    exchange.resume(2, out);
    exchange.resume(2, out);
    REQUIRE(out.size() == 2);
    CHECK(out.front().connection == 2);
    CHECK(out.front().control.request_id == request.control.request_id);
    CHECK(out.front().encoded_control == request.encoded_control);
    CHECK(out.back().control.request_id == 8);

    ControlReply reply;
    reply.request_id = request.control.request_id;
    reply.status = CALIPER_NET_STATUS_OK;
    exchange.receive(ControlReply(reply), 1);
    CHECK(exchange.pending(request.control.request_id));
    exchange.receive(std::move(reply), 2);
    CHECK_FALSE(exchange.has_evaluations());
    CHECK(exchange.take_control_replies().size() == 1);
}
