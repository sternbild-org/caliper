// A producer drops the socket after it reads a scan request. The next
// connection names the same run before it announces interpretation.
#include "embed_fixture.h"
#include "../support/net_hub.h"
#include "compute/live/live_clock.h"
#include "protocol/net/ws_server.h"
#include "runtime/embed/embed_core.h"
#include "runtime/live/live_controls.h"
#include "runtime/live/live_net_source.h"

#include <deque>
#include <functional>
#include <utility>

namespace {
namespace wire = caliper_net::wire;
using caliper_net::Json;

struct ScanServer {
    caliper_net::Server server;
    caliper_net::ConnId connection = 0;
    wire::Identity session{"digits", "digits.py", 1, 1};
    uint32_t subscription = 0;
    std::deque<caliper_net::Bytes> input;
    std::vector<caliper_net::Bytes> requests;

    template<class T>
    void send(const T& message) {
        caliper_net::Bytes bytes;
        REQUIRE(wire::encode(message, &bytes));
        REQUIRE(server.send(connection, bytes.data(), bytes.size()));
    }

    // Keep the exact control frames, including the input section, in receive order.
    void receive(uint16_t until) {
        for (;;) {
            if (input.empty()) {
                for (auto& e : server.poll(-1)) {
                    using Type = caliper_net::Event::Type;
                    if (e.type == Type::Request) {
                        connection = e.conn;
                        REQUIRE(server.accept(connection));
                    } else if (e.type == Type::Message) input.push_back(std::move(e.data));
                }
                continue;
            }
            auto bytes = std::move(input.front());
            input.pop_front();
            wire::Message message;
            const auto decoded = wire::decode(bytes.data(), bytes.size(), &message);
            REQUIRE(decoded.ok());
            if (const auto* ping = std::get_if<wire::Ping>(&message)) send(wire::Pong{ping->nonce});
            if (const auto* sub = std::get_if<wire::Subscribe>(&message)) subscription = sub->sub;
            if (decoded.type == wire::Control::kType) requests.push_back(std::move(bytes));
            if (decoded.type == until) return;
        }
    }

    void sync() {
        send(wire::Ping{1});
        receive(wire::Pong::kType);
    }

    void welcome() {
        wire::Welcome hello;
        hello.role = CALIPER_NET_ROLE_HUB;
        hello.control = true;
        hello.capabilities = {CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_INTERPRETATION};
        send(hello);
        wire::Views views;
        views.session = session.id;
        Json scores = Json::object();
        scores.set("id", 1);
        scores.set("kind", static_cast<int>(CALIPER_NET_KIND_HEATMAP));
        scores.set("name", "eval.reply.scan");
        scores.set("sources", Json::array());
        views.views.push(scores);
        subscription = 0;
        send(views);
        sync();
    }

    void scores(uint64_t seq, float tag) {
        REQUIRE(subscription);
        wire::Snapshot s;
        s.view = "eval.reply.scan";
        s.sub = subscription;
        s.kind = CALIPER_NET_KIND_HEATMAP;
        s.seq = s.stamp_ns = seq;
        const float row[] = {tag, 1, 0};
        s.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {1, 3}, row, sizeof(row));
        send(s);
        sync();
    }

    void capabilities() {
        auto entry = wire::SessionInfo{session, CALIPER_NET_RUN_LIVE, 0}.to_json();
        auto caps = Json::array();
        caps.push(CALIPER_NET_CAP_CONTROLS);
        caps.push(CALIPER_NET_CAP_INTERPRETATION);
        entry.set("capabilities", caps);
        wire::Sessions list;
        list.sessions.push(entry);
        send(list);
        wire::Controls controls;
        controls.run.set("state", CALIPER_NET_RUN_RUNNING);
        send(controls);
        sync();
    }
};

// A stream that the test thread reads, with the evaluations of its panels.
struct Scan {
    std::unique_ptr<CaliperCore, decltype(&caliper_core_shutdown)> core{nullptr, caliper_core_shutdown};
    ScanServer peer;
    std::unique_ptr<caliper_live::NetSource> source;
    caliper_live::RunControls run;
    std::string error;

    bool open() {
        auto desc = base_desc();
        core.reset(caliper_core_create(&desc));
        REQUIRE(core);
        auto canvas = offscreen_desc(1, 1);
        if (caliper_test::force_no_gpu() || !caliper_core_attach_canvas(core.get(), nullptr, &canvas)) return false;
        REQUIRE_MESSAGE(peer.server.listen(0, &error), error);
        const auto url = "ws://127.0.0.1:" + std::to_string(peer.server.port()) + "/v3/stream?token=" + hub_test::kToken;
        source = caliper_live::open_net_source(url, core->renderer->native_device(), &error);
        REQUIRE_MESSAGE(source, error);
        peer.receive(wire::Hello::kType);
        peer.welcome();
        peer.capabilities();
        update();
        return true;
    }

    void update() { run.update(source.get(), caliper_live::now_ns()); }

    // The answer of the host to a request, which can wait for the connection.
    Json request(const char* panel, int tag, bool binary) {
        Json params = Json::object(), shape = Json::array(), input = Json::array();
        shape.push(1);
        input.push("AAAAAA==");
        params.set("shape", shape);
        if (binary) params.set("section", "input");
        else params.set("data_b64", input);
        params.set("reply", "scores");
        params.set("key", panel);
        params.set("tag", tag);
        return binary ? run.interpret("run.eval", params, 0, {1}, std::make_shared<std::vector<uint8_t>>(sizeof(float)))
                      : run.interpret("run.eval", params, 0);
    }

    uint32_t evaluate(const char* panel, int tag, bool binary) {
        const auto result = request(panel, tag, binary);
        peer.receive(wire::Control::kType);
        return id_of(result);
    }

    static uint32_t id_of(const Json& result) {
        uint64_t id = 0;
        REQUIRE_MESSAGE(result.find("request_id"), result.dump());
        REQUIRE(result.find("request_id")->get_u64(&id));
        return static_cast<uint32_t>(id);
    }

    // Closes the connection. The script answers on the next one. `down` runs while no script can answer.
    std::vector<caliper_net::Bytes> reconnect(const std::function<void()>& down = {}) {
        peer.server.abort(peer.connection, CALIPER_NET_CLOSE_GOING_AWAY, "disconnected");
        peer.receive(wire::Hello::kType);
        update();
        if (down) down();
        peer.welcome();
        update();
        CHECK(peer.requests.empty());
        peer.capabilities();
        update();
        // A later control marks the end of the replay, even if no request arrived.
        REQUIRE(source->send_control(CALIPER_NET_OP_PAUSE, "", {}, 0, &error));
        for (;;) {
            peer.receive(wire::Control::kType);
            if (control(peer.requests.back()).op == CALIPER_NET_OP_PAUSE) break;
        }
        peer.requests.pop_back();
        return std::exchange(peer.requests, {});
    }

    static wire::Control control(const caliper_net::Bytes& bytes) {
        wire::Message message;
        REQUIRE(wire::decode(bytes.data(), bytes.size(), &message).ok());
        return std::get<wire::Control>(message);
    }

    // Each request, in receive order, with its panel and its tag.
    static std::vector<std::pair<std::string, int64_t>> tags(const std::vector<caliper_net::Bytes>& requests) {
        std::vector<std::pair<std::string, int64_t>> out;
        for (const auto& bytes : requests) {
            const auto message = control(bytes);
            const auto* params = message.interpretation.find("params");
            int64_t tag = 0;
            REQUIRE(params->find("tag")->get_i64(&tag));
            out.emplace_back(params->find("key")->as_string(), tag);
        }
        return out;
    }

    void answer(uint32_t id) {
        wire::ControlReply reply;
        reply.op = CALIPER_NET_OP_INTERPRET;
        reply.request_id = id;
        reply.status = CALIPER_NET_STATUS_OK;
        reply.result = Json::object();
        peer.send(reply);
        peer.sync();
        update();
    }

    bool waits(uint32_t id) {
        const auto state = run.interpret("run.eval", Json::object(), id);
        REQUIRE_MESSAGE(state.find("pending"), state.dump());
        return state.find("pending")->as_bool();
    }
};

}  // namespace

TEST_CASE("live stream: a scan continues after a disconnect with two evaluations in flight" *
          doctest::test_suite("gpu")) {
    Scan scan;
    if (!scan.open()) CALIPER_SKIP_NO_GPU(caliper_core_last_error(scan.core.get()));
    auto& peer = scan.peer;
    auto& source = scan.source;

    peer.scores(1, 0);
    std::vector<caliper_live::SourceView> views;
    REQUIRE(source->sync(&views));
    REQUIRE(views.size() == 1);
    const auto key = views.front().key;
    auto read_tag = [&](uint64_t after) {
        caliper_live::Snapshot snapshot;
        REQUIRE(source->take(key, after, &snapshot));
        REQUIRE(snapshot.host_base);
        return *static_cast<const float*>(snapshot.host_base);
    };
    CHECK(read_tag(0) == 0);

    const auto first = scan.evaluate("landscape", 1, false);
    const auto second = scan.evaluate("scan", 2, true);
    const auto original = std::exchange(peer.requests, {});
    const auto replay = scan.reconnect();
    MESSAGE("Evaluations after reconnect = " << replay.size());
    REQUIRE(replay == original);
    CHECK(read_tag(0) == 0);

    peer.scores(2, 2);
    for (const auto id : {first, second}) scan.answer(id);
    for (const auto id : {first, second}) CHECK_FALSE(scan.waits(id));
    CHECK(read_tag(1) == 2);
    CHECK(scan.reconnect().empty());   // Neither completed request can run again.
    CHECK(scan.evaluate("scan", 3, true) != second);
    peer.requests.clear();
    ++peer.session.start_unix_ms;
    CHECK(scan.reconnect().empty());   // A different producer must not receive the input.
}

TEST_CASE("live stream: a request that a panel sends while the connection is down goes out on the next connection" *
          doctest::test_suite("gpu")) {
    Scan scan;
    if (!scan.open()) CALIPER_SKIP_NO_GPU(caliper_core_last_error(scan.core.get()));
    const auto flight = scan.evaluate("landscape", 1, false);
    const auto original = std::exchange(scan.peer.requests, {});
    uint32_t after_flight = 0, replaced = 0, fresh = 0;
    const auto requests = scan.reconnect([&] {
        after_flight = Scan::id_of(scan.request("landscape", 2, false));   // the lane has a request in flight
        replaced = Scan::id_of(scan.request("scan", 3, true));
        fresh = Scan::id_of(scan.request("scan", 4, true));                // the newest input of a panel wins
        for (const auto id : {flight, after_flight, replaced, fresh}) CHECK(scan.waits(id));
    });
    using Tags = std::vector<std::pair<std::string, int64_t>>;
    CHECK(Scan::tags(requests) == Tags{{"landscape", 1}, {"scan", 4}});
    CHECK(requests.front() == original.front());

    scan.answer(flight);   // The lane goes on with the request that waited.
    scan.peer.receive(wire::Control::kType);
    CHECK(Scan::tags(scan.peer.requests) == Tags{{"landscape", 2}});
    scan.answer(Scan::control(scan.peer.requests.back()).request_id);
    scan.answer(Scan::control(requests.back()).request_id);
    for (const auto id : {flight, after_flight, replaced, fresh}) CHECK_FALSE(scan.waits(id));
}

TEST_CASE("live stream: a request that waits for the connection ends when another producer takes the port" *
          doctest::test_suite("gpu")) {
    Scan scan;
    if (!scan.open()) CALIPER_SKIP_NO_GPU(caliper_core_last_error(scan.core.get()));
    scan.answer(scan.evaluate("scan", 1, true));
    scan.peer.requests.clear();
    uint32_t waiting = 0;
    ++scan.peer.session.start_unix_ms;
    CHECK(scan.reconnect([&] { waiting = Scan::id_of(scan.request("scan", 2, true)); }).empty());
    const auto state = scan.run.interpret("run.eval", Json::object(), waiting);
    CHECK(state.find("error"));
}
