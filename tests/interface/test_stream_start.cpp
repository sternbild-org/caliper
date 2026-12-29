// The first exchange of a stream that a window attaches. The server is on the
// test thread. Each pass of a loop is a frame of the window.
#include "embed_fixture.h"
#include "../support/net_hub.h"
#include "runtime/embed/embed_core.h"
#include "runtime/live/live_attach.h"
#include "runtime/live/live_net_source.h"

#include <atomic>
#include <optional>
#include <thread>

namespace {
namespace wire = caliper_net::wire;
using caliper_net::Json;
using caliper_live::NetSource;

struct StartServer {
    caliper_net::Server server;
    caliper_net::ConnId connection = 0;
    std::vector<std::string> attached;   // the sessions that the window named
    bool hello = false, pong = false;

    template<class T>
    void send(const T& message) {
        caliper_net::Bytes bytes;
        REQUIRE(wire::encode(message, &bytes));
        REQUIRE(server.send(connection, bytes.data(), bytes.size()));
    }

    void poll() {
        for (auto& e : server.poll(0)) {
            using Type = caliper_net::Event::Type;
            if (e.type == Type::Request) {
                connection = e.conn;
                REQUIRE(server.accept(connection));
            } else if (e.type == Type::Message) {
                wire::Message message;
                REQUIRE(wire::decode(e.data.data(), e.data.size(), &message).ok());
                if (std::holds_alternative<wire::Hello>(message)) hello = true;
                if (std::holds_alternative<wire::Pong>(message)) pong = true;
                if (const auto* a = std::get_if<wire::Attach>(&message)) attached.push_back(a->session.value_or(""));
            }
        }
    }

    void welcome() {
        wire::Welcome m;
        m.role = CALIPER_NET_ROLE_HUB;
        send(m);
    }

    void sessions(const std::vector<std::string>& ids) {
        wire::Sessions m;
        for (const auto& id : ids)
            m.sessions.push(wire::SessionInfo{wire::Identity{id, "train.py", 7, 1}, CALIPER_NET_RUN_LIVE, 0}.to_json());
        send(m);
    }
};

struct StreamStart {
    std::unique_ptr<CaliperCore, decltype(&caliper_core_shutdown)> core{nullptr, caliper_core_shutdown};
    StartServer peer;
    caliper_live::Attachment window;
    std::unique_ptr<NetSource> source;
    std::optional<std::string> ended;   // the reason, "" for a stream that the window takes

    bool ready() {
        auto desc = base_desc();
        core.reset(caliper_core_create(&desc));
        REQUIRE(core);
        auto canvas = offscreen_desc(1, 1);
        std::string error;
        REQUIRE_MESSAGE(peer.server.listen(0, &error), error);
        return !caliper_test::force_no_gpu() && caliper_core_attach_canvas(core.get(), nullptr, &canvas);
    }

    void begin(const std::string& session = {}, std::function<bool()> producer_runs = {}) {
        const auto url = "ws://127.0.0.1:" + std::to_string(peer.server.port()) + "/v3/stream?token=" + hub_test::kToken +
                         (session.empty() ? "" : "&session=" + session);
        window.begin_stream(core->renderer.get(), url, false, std::move(producer_runs), [this](auto stream, auto reason) {
            source = std::move(stream);
            ended = std::move(reason);
        });
        while (!peer.hello && !ended) frame();
        REQUIRE(peer.hello);
    }

    void frame() {
        peer.poll();
        window.poll_stream();
        std::this_thread::yield();
    }

    // The receiver reads in order. A PONG says that it read the answer before the PING and still waits for more.
    void answer_read() {
        peer.send(wire::Ping{1});
        while (!ended && !peer.pong) frame();
    }
};

}  // namespace

TEST_CASE("stream start: the window takes a stream whose server answers without a session, with the reason") {
    StreamStart start;
    if (!start.ready()) CALIPER_SKIP_NO_GPU(caliper_core_last_error(start.core.get()));
    auto& peer = start.peer;
    std::string want, reason;   // the start of the reason
    std::vector<std::string> listed;
    bool refuse = false;
    SUBCASE("no live run") { reason = "the server holds no live"; }
    SUBCASE("refusal after the frame reads an empty session list") {
        reason = "the server holds no live";
        refuse = true;
    }
    SUBCASE("several live runs") {
        listed = {"a", "b"};
        reason = "the server holds 2 live";
    }
    SUBCASE("without the run of the link") {
        listed = {"a"};
        want = "c";
        reason = "the server does not have the requested session";
    }
    SUBCASE("a run that ends before the attach") {
        listed = {"c"};
        want = "c";
        reason = "the server reported not_attached";
    }
    start.begin(want);
    peer.welcome();
    peer.sessions(listed);
    if (listed == std::vector{want}) {
        while (peer.attached.empty()) start.frame();
        CHECK(peer.attached == listed);
        wire::Error gone;
        gone.code = CALIPER_NET_ERR_NOT_ATTACHED;
        gone.in_reply_to = CALIPER_NET_MSG_ATTACH;
        peer.send(gone);
    }
    start.answer_read();
    REQUIRE(start.ended);
    CHECK(*start.ended == "");
    REQUIRE(start.source);
    CHECK(start.source->pending());
    CHECK(start.source->problem().rfind(reason, 0) == 0);

    // Hold the frame's read while the receiver resumes. The receiver cannot
    // consume the close until accept_stream releases it.
    const auto& frame = start.source->frame_status();
    REQUIRE(frame.ready == NetSource::Ready::Pending);
    REQUIRE(frame.alive);
    if (refuse) {
        peer.server.close(peer.connection, CALIPER_NET_CLOSE_ROLE_REFUSED);
        peer.poll();   // The server flushes the close before the window releases the receiver.
    }
    start.source->accept_stream({});
    if (refuse) {
        while (start.source->pending()) start.frame();
        REQUIRE_FALSE(start.source->producer_alive());
        CHECK(frame.ready == NetSource::Ready::Pending);
        CHECK(frame.alive);
        const auto& host = start.source->frame_status();
        CHECK(host.state == NetSource::AttachmentState::pending);
        CHECK(host.problem.rfind(reason, 0) == 0);
        const auto& next = start.source->read_frame_status();
        CHECK(next.ready == NetSource::Ready::Failed);
        CHECK_FALSE(next.alive);
        CHECK(next.state == NetSource::AttachmentState::ended);
        CHECK(next.problem == "the server does not take viewers");
        return;
    }

    // The stream continues as for every other viewer: a session that starts attaches.
    wire::Views views;
    views.session = want.empty() ? "a" : want;
    peer.sessions({*views.session});
    peer.send(views);
    while (start.source->pending()) start.frame();
    CHECK(start.source->attachment_state() == NetSource::AttachmentState::attached);
    CHECK(start.source->label() == *views.session);
    CHECK(start.source->problem() == "");
    CHECK(frame.ready == NetSource::Ready::Pending);
    const auto& next = start.source->read_frame_status();
    CHECK(next.ready == NetSource::Ready::Attached);
    CHECK(next.session == *views.session);
    CHECK(next.problem.empty());
}

TEST_CASE("stream start: the end of the process of the script ends the attach with its reason") {
    StreamStart start;
    if (!start.ready()) CALIPER_SKIP_NO_GPU(caliper_core_last_error(start.core.get()));
    std::atomic<bool> runs{true};   // the receiver reads it also
    start.begin({}, [&] { return runs.load(); });
    CHECK_FALSE(start.ended);
    runs = false;
    start.frame();
    REQUIRE(start.ended);
    CHECK_FALSE(start.source);
    CHECK(*start.ended == "the process of the script has ended");
}
