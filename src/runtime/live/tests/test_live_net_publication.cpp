// Check view identity and frame lifetime across network publications.
#include "runtime/live/live_net_publication.h"

#include "runtime/live/live_net_source_internal.h"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using caliper_live::NetPublication;
using caliper_live::SourceView;
using caliper_net::Json;
namespace wire = caliper_net::wire;

TEST_CASE("the frame keeps its view until it receives the next list") {
    NetPublication publication;
    NetPublication::Receiver receiver;
    NetPublication::Frame frame;
    std::vector<SourceView> views;
    REQUIRE(publication.sync(frame, &views));
    CHECK_FALSE(publication.sync(frame, &views));

    wire::ViewInfo info;
    info.id = 7;
    info.name = "samples";
    info.kind = CALIPER_NET_KIND_POINTS;
    auto view = receiver.create(info);
    publication.publish({view}, {}, receiver, "run");
    CHECK(receiver.same_session("run"));
    CHECK(receiver.session_changed("other"));
    CHECK(NetPublication::match(publication.snapshot(), info) == view);
    REQUIRE(publication.sync(frame, &views));
    REQUIRE(views.size() == 1);
    CHECK(frame.find(view->key) == view.get());
    CHECK(frame.find(info.name) == view.get());

    ++info.id;
    CHECK_FALSE(NetPublication::match(publication.snapshot(), info));
    auto next = receiver.create(info);
    publication.publish({next}, {}, receiver, "run");
    CHECK_FALSE(publication.find(view->key));
    CHECK(frame.find(info.name) == view.get());
    REQUIRE(publication.sync(frame, &views));
    CHECK(frame.find(info.name) == next.get());
    CHECK_FALSE(frame.find(view->key));
}

TEST_CASE("an offer and a resolved data view share the local publication sequence") {
    NetPublication::Receiver receiver;
    wire::Views message;
    auto& info = message.list.emplace_back();
    info.name = "loss";
    info.kind = CALIPER_NET_KIND_SERIES;
    message.views.push(Json::object_of({{"name", info.name}}));
    auto view = receiver.create(info);
    NetPublication::set_offers({view}, message);
    view->resolve(Json::object_of({{"source", "history"}}));
    Json reply, offer;
    view->data_view(&reply, &offer);
    CHECK(offer.dump() == message.views.at(0).dump());
    REQUIRE(reply.find("source"));
    CHECK(reply.find("source")->as_string() == "history");
    CHECK(view->sequence() == 0);
    CHECK(view->advance() == 1);
    CHECK(view->advance() == 2);
}
