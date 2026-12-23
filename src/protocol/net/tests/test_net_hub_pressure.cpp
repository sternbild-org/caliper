// The hub owns its retained frames. A producer and a viewer on the test
// thread drive a hub on its own thread. Peer failures fail the test, and
// the test stops and joins the hub before its state goes out of scope.
#include <doctest/doctest.h>

#include "protocol/base/memory_pressure.h"
#include "protocol/net/hub.h"
#include "protocol/net/wire.h"
#include "protocol/net/ws.h"
#include "../../../../tests/support/scoped_env.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <thread>
#include <variant>
#include <vector>

TEST_CASE("memory_pressure: notify_for_test(kWarning) triggers Hub::shrink_for_pressure idle eviction") {
    using caliper_host::MemoryPressureLevel;
    namespace wire = caliper_net::wire;
    using caliper_net::Hub;
    using caliper_net::HubOptions;
    using caliper_net::Json;

    // The monitor applies the environment override to test notifications too.
    caliper_test::ScopedEnv clear_override("CALIPER_MEMORY_PRESSURE_OVERRIDE", nullptr);
    const std::string token = "budget_pressure_token-0123456789";
    HubOptions opt;
    opt.token = token;
    Hub hub(opt);
    hub.memory_pressure_monitor().notify_for_test(MemoryPressureLevel::kNormal);
    std::string err;
    REQUIRE_MESSAGE(hub.listen(&err), err);
    std::thread hub_thread([&] { hub.run(); });
    struct StopHub {
        Hub* h;
        std::thread* t;
        ~StopHub() {
            h->stop();
            if (t->joinable()) t->join();
        }
    } stopper{&hub, &hub_thread};

    const std::string url =
        "ws://127.0.0.1:" + std::to_string(hub.port()) + "/v3/stream?token=" + token;

    auto send_msg = [](caliper_net::Client& client, const wire::Message& m) {
        std::vector<uint8_t> bytes;
        std::string enc_err;
        REQUIRE_MESSAGE(wire::encode(m, &bytes, &enc_err), enc_err);
        REQUIRE(client.send(bytes.data(), bytes.size()));
    };

    auto decode_msg = [](const caliper_net::Event& e, const char* peer) {
        REQUIRE_MESSAGE(e.binary, peer, " received a text frame");
        wire::Message m;
        const auto r = wire::decode(e.data.data(), e.data.size(), &m);
        REQUIRE_MESSAGE(r.ok(), peer, " received an invalid frame (", r.reason, " ", r.message, ")");
        if (const auto* error = std::get_if<wire::Error>(&m)) {
            FAIL(peer, " received ", error->code, " (", error->message, ")");
        }
        return m;
    };

    caliper_net::Client producer;
    caliper_net::Client viewer;
    REQUIRE_MESSAGE(producer.connect(url, &err), err);

    bool prod_open = false, prod_welcomed = false;
    bool view_open = false, view_attached = false, view_got_snap = false;
    bool heat_subscribed = false, heat_accepted = false;
    uint32_t up_heat_sub = 0;
    uint32_t up_loss_sub = 0;
    constexpr size_t series_samples = CALIPER_NET_SERIES_RETAIN_MIN + 1;
    constexpr uint32_t views_ping_nonce = 1, pressure_ping_nonce = 2;
    bool pressure_pong = false;

    auto pump_peers = [&] {
        for (const auto& e : producer.poll(0)) {
            REQUIRE_MESSAGE(e.type != caliper_net::Event::Type::Closed,
                            "Producer disconnected (", e.code, " ", e.reason, ")");
            if (e.type == caliper_net::Event::Type::Open) {
                prod_open = true;
                wire::Hello h;
                h.role = CALIPER_NET_ROLE_PRODUCER;
                h.capabilities = {CALIPER_NET_CAP_EVENTS};
                wire::Identity id;
                id.id = "pressure-run";
                id.script = "train.py";
                id.pid = 4242;
                id.start_unix_ms = 1763200000000ull;
                h.session = id.to_json();
                send_msg(producer, h);
            } else if (e.type == caliper_net::Event::Type::Message) {
                const auto m = decode_msg(e, "Producer");
                if (const auto* ping = std::get_if<wire::Ping>(&m)) {
                    send_msg(producer, wire::Pong{ping->nonce});
                } else if (const auto* pong = std::get_if<wire::Pong>(&m)) {
                    if (pong->nonce == views_ping_nonce) {
                        REQUIRE_MESSAGE(up_loss_sub != 0, "The hub did not subscribe to loss after VIEWS");
                    } else {
                        REQUIRE(pong->nonce == pressure_ping_nonce);
                        pressure_pong = true;
                    }
                } else if (std::holds_alternative<wire::Welcome>(m)) {
                    prod_welcomed = true;
                    Json views = Json::array();
                    Json heat = Json::object();
                    heat.set("id", 1);
                    heat.set("name", "heat");
                    heat.set("kind", (int)CALIPER_NET_KIND_HEATMAP);
                    heat.set("sources", Json::array());
                    views.push(heat);
                    Json loss = Json::object();
                    loss.set("id", 2);
                    loss.set("name", "loss");
                    loss.set("kind", (int)CALIPER_NET_KIND_SERIES);
                    loss.set("sources", Json::array());
                    views.push(loss);
                    wire::Views v;
                    v.views = views;
                    send_msg(producer, v);
                    // The hub requests each series during VIEWS, before the next reply.
                    send_msg(producer, wire::Ping{views_ping_nonce});
                } else if (auto* sub = std::get_if<wire::Subscribe>(&m)) {
                    wire::ViewReply rep;
                    rep.request_id = sub->request_id;
                    rep.sub = sub->sub;
                    rep.view = sub->view;
                    rep.data_view = Json::object();
                    send_msg(producer, rep);
                    if (sub->view == "heat") {
                        up_heat_sub = sub->sub;
                        std::vector<float> payload(64 * 64, 1.0f);
                        wire::Snapshot s;
                        s.sub = sub->sub;
                        s.view = "heat";
                        s.seq = 1;
                        s.stamp_ns = 1000;
                        s.kind = CALIPER_NET_KIND_HEATMAP;
                        s.data_view = Json::object();
                        s.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {64, 64},
                                                     payload.data(), payload.size() * sizeof(float));
                        s.stats = {1.0, 1.0};
                        send_msg(producer, s);
                    } else if (sub->view == "loss") {
                        up_loss_sub = sub->sub;
                        std::vector<float> vals(series_samples, 0.25f);
                        wire::Series ser;
                        ser.sub = sub->sub;
                        ser.view = "loss";
                        ser.start = 0;
                        ser.total = series_samples;
                        ser.stamp_ns = 1000;
                        ser.values = wire::Section::make("values", CALIPER_NET_DTYPE_F32,
                                                         {static_cast<int64_t>(series_samples)},
                                                         vals.data(), vals.size() * sizeof(float));
                        send_msg(producer, ser);
                    }
                }
            }
        }
        for (const auto& e : viewer.poll(0)) {
            REQUIRE_MESSAGE(e.type != caliper_net::Event::Type::Closed,
                            "Viewer disconnected (", e.code, " ", e.reason, ")");
            if (e.type == caliper_net::Event::Type::Open) {
                view_open = true;
                wire::Hello h;
                h.role = CALIPER_NET_ROLE_VIEWER;
                send_msg(viewer, h);
            } else if (e.type == caliper_net::Event::Type::Message) {
                const auto m = decode_msg(e, "Viewer");
                if (const auto* ping = std::get_if<wire::Ping>(&m)) {
                    send_msg(viewer, wire::Pong{ping->nonce});
                } else if (const auto* reply = std::get_if<wire::ViewReply>(&m)) {
                    REQUIRE(reply->request_id == 1);
                    REQUIRE(reply->sub == 1);
                    REQUIRE(reply->view == "heat");
                    REQUIRE_MESSAGE(reply->error.is_null(), "Heat subscription failed (", reply->error.dump(), ")");
                    heat_accepted = true;
                } else if (const auto* v = std::get_if<wire::Views>(&m)) {
                    if (!v->session || v->session->empty()) continue;
                    view_attached = true;
                    const bool has_heat = std::any_of(v->list.begin(), v->list.end(), [](const wire::ViewInfo& view) {
                        return view.name == "heat";
                    });
                    if (!heat_subscribed && has_heat) {
                        wire::Subscribe sub;
                        sub.sub = 1;
                        sub.view = "heat";
                        sub.request_id = 1;
                        sub.data_view = Json::object();
                        send_msg(viewer, sub);
                        heat_subscribed = true;
                    }
                } else if (const auto* snap = std::get_if<wire::Snapshot>(&m)) {
                    REQUIRE(heat_accepted);
                    REQUIRE(snap->sub == 1);
                    REQUIRE(snap->view == "heat");
                    REQUIRE(snap->seq == 1);
                    view_got_snap = true;
                }
            }
        }
    };

    const auto pump_until = [&](auto ready) {
        while (!ready()) {
            pump_peers();
            std::this_thread::yield();
        }
    };

    pump_until([&] { return prod_open && prod_welcomed && up_loss_sub != 0 && hub.stats().series_in != 0; });
    REQUIRE_MESSAGE(viewer.connect(url, &err), err);
    pump_until([&] {
        return view_open && view_attached && view_got_snap && up_heat_sub != 0 && hub.stats().snapshots_in != 0;
    });
    const auto active = hub.stats();
    REQUIRE(active.viewer_subscriptions == 1);
    REQUIRE(active.retained_snapshot_bytes > 0);
    REQUIRE(active.retained_series_bytes > CALIPER_NET_SERIES_RETAIN_MIN * sizeof(float));

    // Unsubscribe viewer from "heat" so the channel becomes idle with a cached snapshot.
    wire::Unsubscribe unsub;
    unsub.sub = 1;
    send_msg(viewer, unsub);
    pump_until([&] { return hub.stats().viewer_subscriptions == 0; });
    const auto idle = hub.stats();
    REQUIRE(idle.viewers == 1);
    REQUIRE(idle.retained_snapshot_bytes > 0);

    // Drive memory pressure warning through the monitor -> Hub::shrink_for_pressure().
    hub.memory_pressure_monitor().notify_for_test(MemoryPressureLevel::kWarning);

    // The hub processes pressure and publishes stats before it flushes the Pong.
    send_msg(producer, wire::Ping{pressure_ping_nonce});
    pump_until([&] { return pressure_pong; });

    const auto shrunk = hub.stats();
    CHECK(shrunk.retained_snapshot_bytes == 0);
    CHECK(shrunk.retained_series_bytes == CALIPER_NET_SERIES_RETAIN_MIN * sizeof(float));
}
