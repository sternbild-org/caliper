// A producer drops the socket after it reads a scan request. The next
// connection names the same run before it announces interpretation.
#include "embed_fixture.h"
#include "../support/net_hub.h"
#include "compute/live/live_clock.h"
#include "runtime/embed/embed_core.h"
#include "runtime/live/live_controls.h"
#include "runtime/live/live_net_source.h"

#include <deque>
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

}  // namespace

TEST_CASE("live stream: a scan continues after a disconnect with two evaluations in flight") {
    auto desc = base_desc();
    std::unique_ptr<CaliperCore, decltype(&caliper_core_shutdown)> core(caliper_core_create(&desc), caliper_core_shutdown);
    REQUIRE(core);
    auto canvas = offscreen_desc(1, 1);
    if (caliper_test::force_no_gpu() || !caliper_core_attach_canvas(core.get(), nullptr, &canvas))
        CALIPER_SKIP_NO_GPU(caliper_core_last_error(core.get()));

    ScanServer peer;
    std::string error;
    REQUIRE_MESSAGE(peer.server.listen(0, &error), error);
    const auto url = "ws://127.0.0.1:" + std::to_string(peer.server.port()) + "/v3/stream?token=" + hub_test::kToken;
    auto source = caliper_live::open_net_source(url, core->renderer->native_device(), &error);
    REQUIRE_MESSAGE(source, error);
    peer.receive(wire::Hello::kType);
    peer.welcome();
    peer.capabilities();
    caliper_live::RunControls run;
    auto update = [&] { run.update(source.get(), caliper_live::now_ns()); };
    update();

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

    auto evaluate = [&](const char* panel, int tag, bool binary) {
        Json params = Json::object(), shape = Json::array(), input = Json::array();
        shape.push(1);
        input.push("AAAAAA==");
        params.set("shape", shape);
        if (binary) params.set("section", "input");
        else params.set("data_b64", input);
        params.set("reply", "scores");
        params.set("key", panel);
        params.set("tag", tag);
        const auto result = binary
            ? run.interpret("run.eval", params, 0, {1}, std::make_shared<std::vector<uint8_t>>(sizeof(float)))
            : run.interpret("run.eval", params, 0);
        uint64_t id = 0;
        REQUIRE(result.find("request_id"));
        REQUIRE(result.find("request_id")->get_u64(&id));
        peer.receive(wire::Control::kType);
        return static_cast<uint32_t>(id);
    };
    auto reconnect = [&] {
        peer.server.abort(peer.connection, CALIPER_NET_CLOSE_GOING_AWAY, "disconnected");
        peer.receive(wire::Hello::kType);
        update();
        peer.welcome();
        update();
        CHECK(peer.requests.empty());
        peer.capabilities();
        update();
        // A later control marks the end of the replay, even if no request arrived.
        REQUIRE(source->send_control(CALIPER_NET_OP_PAUSE, "", {}, 0, &error));
        for (;;) {
            peer.receive(wire::Control::kType);
            wire::Message message;
            const auto& bytes = peer.requests.back();
            REQUIRE(wire::decode(bytes.data(), bytes.size(), &message).ok());
            if (std::get<wire::Control>(message).op == CALIPER_NET_OP_PAUSE) break;
        }
        peer.requests.pop_back();
        return std::exchange(peer.requests, {});
    };

    const auto first = evaluate("landscape", 1, false);
    const auto second = evaluate("scan", 2, true);
    const auto original = std::exchange(peer.requests, {});
    const auto replay = reconnect();
    MESSAGE("Evaluations after reconnect = " << replay.size());
    REQUIRE(replay == original);
    CHECK(read_tag(0) == 0);

    peer.scores(2, 2);
    for (const auto id : {first, second}) {
        wire::ControlReply reply;
        reply.op = CALIPER_NET_OP_INTERPRET;
        reply.request_id = id;
        reply.status = CALIPER_NET_STATUS_OK;
        reply.result = Json::object();
        peer.send(reply);
    }
    peer.sync();
    update();
    for (const auto id : {first, second}) {
        const auto answer = run.interpret("run.eval", Json::object(), id);
        REQUIRE(answer.find("pending"));
        CHECK_FALSE(answer.find("pending")->as_bool());
    }
    CHECK(read_tag(1) == 2);
    CHECK(reconnect().empty());   // Neither completed request can run again.
    CHECK(evaluate("scan", 3, true) != second);
    peer.requests.clear();
    ++peer.session.start_unix_ms;
    CHECK(reconnect().empty());   // A different producer must not receive the input.
}
