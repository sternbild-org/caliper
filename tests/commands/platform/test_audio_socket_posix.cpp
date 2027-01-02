#include "../audio_wire_fixture.h"
#include "../../support/scoped_env.h"
#include "app/api/api_server.h"
#include "protocol/net/hub.h"
#include "protocol/net/net_sender.h"
#include "protocol/net/ws_client.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {
Json make_series_view_entry(uint64_t id, const std::string& name) {
    Json d = Json::object();
    d.set("id", id);
    d.set("name", name);
    d.set("kind", int64_t(CALIPER_NET_KIND_SERIES));
    d.set("sources", Json::array());
    return d;
}

bool has_cap(const std::vector<std::string>& caps, const char* name) {
    return std::find(caps.begin(), caps.end(), name) != caps.end();
}


const std::string kAudioHubToken = "audio_hub_token-0123456789abcdef";

struct AudioHubRunner {
    std::unique_ptr<caliper_net::Hub> hub;
    std::thread thread;
    explicit AudioHubRunner(bool allow_audio) {
        caliper_net::HubOptions o;
        o.token = kAudioHubToken;
        o.allow_audio = allow_audio;
        hub = std::make_unique<caliper_net::Hub>(std::move(o));
        std::string err;
        REQUIRE_MESSAGE(hub->listen(&err), err);
        thread = std::thread([this] { hub->run(); });
    }
    ~AudioHubRunner() {
        hub->stop();
        thread.join();
    }
    std::string url() const {
        return "ws://127.0.0.1:" + std::to_string(hub->port()) + CALIPER_NET_PATH + "?" +
               CALIPER_NET_TOKEN_PARAM + "=" + kAudioHubToken;
    }
};

struct FrameIn {
    std::shared_ptr<Bytes> buf;
    wire::Message msg;
};

struct WsPeer {
    caliper_net::Client c;
    std::string role;
    std::vector<std::string> caps;
    Json session;
    bool open = false;
    bool welcomed = false;
    bool closed = false;
    wire::Welcome welcome;
    std::deque<FrameIn> inbox;

    WsPeer(std::string r, std::vector<std::string> cs, Json sess = {})
        : role(std::move(r)), caps(std::move(cs)), session(std::move(sess)) {}

    bool connect(const std::string& url) {
        std::string err;
        return c.connect(url, &err);
    }

    void send(const wire::Message& m) {
        Bytes b;
        REQUIRE(wire::encode(m, &b));
        c.send(b.data(), b.size());
    }

    void poll(int ms) {
        for (auto& e : c.poll(ms)) {
            using T = caliper_net::Event::Type;
            if (e.type == T::Open && !open) {
                open = true;
                wire::Hello h;
                h.role = role;
                h.capabilities = caps;
                if (session.is_object()) h.session = session;
                send(h);
            } else if (e.type == T::Message) {
                FrameIn in;
                in.buf = std::make_shared<Bytes>(std::move(e.data));
                if (wire::decode(in.buf->data(), in.buf->size(), &in.msg).ok()) {
                    if (auto* w = std::get_if<wire::Welcome>(&in.msg)) {
                        welcomed = true;
                        welcome = *w;
                    } else if (auto* p = std::get_if<wire::Ping>(&in.msg)) {
                        send(wire::Pong{p->nonce});
                    }
                    inbox.push_back(std::move(in));
                }
            } else if (e.type == T::Closed) {
                closed = true;
            }
        }
    }

    template <typename MsgT>
    const MsgT* last() const {
        for (auto it = inbox.rbegin(); it != inbox.rend(); ++it) {
            if (auto* p = std::get_if<MsgT>(&it->msg)) return p;
        }
        return nullptr;
    }

    template <typename MsgT>
    const FrameIn* last_frame() const {
        for (auto it = inbox.rbegin(); it != inbox.rend(); ++it) {
            if (std::holds_alternative<MsgT>(it->msg)) return &(*it);
        }
        return nullptr;
    }
};

bool pump_until(std::vector<WsPeer*> peers, const std::function<bool()>& cond) {
    // Each peer owns its own writes. No peer can block the others while they share this thread.
    while (!cond()) {
        for (WsPeer* peer : peers) {
            if (peer->closed) return false;
            peer->poll(peers.size() == 1 ? -1 : 0);
        }
    }
    return true;
}

// ---- Raw HTTP helpers (matching src/app/api/tests/platform/test_api_posix.cpp) -------------------------

struct HttpResp {
    int status = 0;
    std::map<std::string, std::string> headers;
    std::string body;
};

HttpResp parse_http_resp(const std::string& raw) {
    HttpResp r;
    const size_t end = raw.find("\r\n\r\n");
    if (raw.size() < 12 || end == std::string::npos) return r;
    r.status = std::atoi(raw.substr(9, 3).c_str());
    std::istringstream head(raw.substr(0, end));
    std::string line;
    std::getline(head, line);
    while (std::getline(head, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t c = line.find(':');
        if (c == std::string::npos) continue;
        std::string name = line.substr(0, c);
        for (char& ch : name) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        size_t v = c + 1;
        while (v < line.size() && line[v] == ' ') ++v;
        r.headers[name] = line.substr(v);
    }
    r.body = raw.substr(end + 4);
    return r;
}

HttpResp http_req(uint16_t port, const std::string& method, const std::string& target,
                  const std::string& extra = {}, const std::string& host = {}, const std::string& body = {}) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return {};
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
        ::close(fd);
        return {};
    }
    const std::string h = host.empty() ? "127.0.0.1:" + std::to_string(port) : host;
    const std::string request = method + " " + target + " HTTP/1.1\r\nHost: " + h + "\r\n" + extra + "\r\n" + body;
    ::send(fd, request.data(), request.size(), 0);
    std::string raw;
    char buf[65536];
    for (;;) {
        const ssize_t n = ::recv(fd, buf, sizeof buf, 0);
        if (n <= 0) break;
        raw.append(buf, static_cast<size_t>(n));
    }
    ::close(fd);
    return parse_http_resp(raw);
}

}  // namespace

TEST_SUITE("audio") {

TEST_CASE("audio hub: default allow_audio=false hides kind 9 and refuses SUBSCRIBE") {
    AudioHubRunner runner(/*allow_audio=*/false);

    Json ident = wire::Identity{"prod-audio-off", "audio_off.py", 101, 1}.to_json();
    WsPeer producer(CALIPER_NET_ROLE_PRODUCER, {CALIPER_NET_CAP_AUDIO, CALIPER_NET_CAP_TIMELINES}, ident);
    WsPeer viewer(CALIPER_NET_ROLE_VIEWER, {CALIPER_NET_CAP_AUDIO, CALIPER_NET_CAP_TIMELINES});
    REQUIRE(producer.connect(runner.url()));
    REQUIRE(viewer.connect(runner.url()));
    REQUIRE(pump_until({&producer, &viewer}, [&] { return producer.welcomed && viewer.welcomed; }));

    CHECK_FALSE(has_cap(producer.welcome.capabilities, CALIPER_NET_CAP_AUDIO));
    CHECK_FALSE(has_cap(viewer.welcome.capabilities, CALIPER_NET_CAP_AUDIO));

    wire::Views v;
    v.views.push(make_series_view_entry(1, "loss"));
    v.views.push(make_audio_view_entry(2, "speech", 16, 2, 16000));
    producer.send(v);

    wire::Attach a;
    a.session = "prod-audio-off";
    viewer.send(a);

    REQUIRE(pump_until({&producer, &viewer}, [&] {
        return viewer.last<wire::Views>() != nullptr && viewer.last<wire::Views>()->views.size() > 0;
    }));
    const auto* got_views = viewer.last<wire::Views>();
    REQUIRE(got_views->views.size() == 1);
    CHECK(got_views->views.at(0).find("name")->as_string() == "loss");

    wire::Subscribe sub;
    sub.request_id = 1;
    sub.sub = 1;
    sub.view = "speech";
    sub.data_view = Json::object();
    viewer.send(sub);

    REQUIRE(pump_until({&producer, &viewer}, [&] { return viewer.last<wire::ViewReply>() != nullptr; }));
    const auto* rep = viewer.last<wire::ViewReply>();
    REQUIRE(rep->error.is_object());
    CHECK(rep->error.find("code")->as_string() == CALIPER_NET_ERR_UNKNOWN_VIEW);
}

TEST_CASE("audio hub: allow_audio=true forwards bit-exact audio and hides from non-audio peers") {
    AudioHubRunner runner(/*allow_audio=*/true);

    Json ident = wire::Identity{"prod-audio-on", "audio_on.py", 102, 1}.to_json();
    WsPeer producer(CALIPER_NET_ROLE_PRODUCER, {CALIPER_NET_CAP_AUDIO, CALIPER_NET_CAP_TIMELINES}, ident);
    WsPeer audio_viewer(CALIPER_NET_ROLE_VIEWER, {CALIPER_NET_CAP_AUDIO, CALIPER_NET_CAP_TIMELINES});
    WsPeer plain_viewer(CALIPER_NET_ROLE_VIEWER, {CALIPER_NET_CAP_TIMELINES});
    REQUIRE(producer.connect(runner.url()));
    REQUIRE(audio_viewer.connect(runner.url()));
    REQUIRE(plain_viewer.connect(runner.url()));
    REQUIRE(pump_until({&producer, &audio_viewer, &plain_viewer},
                       [&] { return producer.welcomed && audio_viewer.welcomed && plain_viewer.welcomed; }));

    CHECK(has_cap(producer.welcome.capabilities, CALIPER_NET_CAP_AUDIO));
    CHECK(has_cap(audio_viewer.welcome.capabilities, CALIPER_NET_CAP_AUDIO));
    CHECK(has_cap(plain_viewer.welcome.capabilities, CALIPER_NET_CAP_AUDIO));

    wire::Views v;
    v.views.push(make_series_view_entry(1, "loss"));
    v.views.push(make_audio_view_entry(2, "speech", 16, 2, 48000));
    producer.send(v);

    wire::Attach a;
    a.session = "prod-audio-on";
    audio_viewer.send(a);
    plain_viewer.send(a);

    REQUIRE(pump_until({&producer, &audio_viewer, &plain_viewer}, [&] {
        return audio_viewer.last<wire::Views>() != nullptr && audio_viewer.last<wire::Views>()->views.size() == 2 &&
               plain_viewer.last<wire::Views>() != nullptr && plain_viewer.last<wire::Views>()->views.size() > 0;
    }));
    REQUIRE(plain_viewer.last<wire::Views>()->views.size() == 1);
    CHECK(plain_viewer.last<wire::Views>()->views.at(0).find("name")->as_string() == "loss");
    REQUIRE(audio_viewer.last<wire::Views>()->views.size() == 2);
    CHECK(json_i64(audio_viewer.last<wire::Views>()->views.at(1).find("kind")) == CALIPER_NET_KIND_AUDIO);
    CHECK(json_i64(audio_viewer.last<wire::Views>()->views.at(1).find("sample_rate")) == 48000);

    // Plain viewer cannot subscribe to kind 9.
    {
        wire::Subscribe s;
        s.request_id = 1;
        s.sub = 1;
        s.view = "speech";
        s.data_view = Json::object();
        plain_viewer.send(s);
        REQUIRE(pump_until({&producer, &plain_viewer}, [&] { return plain_viewer.last<wire::ViewReply>() != nullptr; }));
        CHECK(plain_viewer.last<wire::ViewReply>()->error.find("code")->as_string() == CALIPER_NET_ERR_UNKNOWN_VIEW);
    }

    // Audio viewer with non-empty data_view gets bad_data_view.
    {
        wire::Subscribe s;
        s.request_id = 2;
        s.sub = 1;
        s.view = "speech";
        Json dv = Json::object();
        dv.set("source", "samples");
        s.data_view = std::move(dv);
        audio_viewer.send(s);
        REQUIRE(pump_until({&producer, &audio_viewer}, [&] { return audio_viewer.last<wire::ViewReply>() != nullptr; }));
        CHECK(audio_viewer.last<wire::ViewReply>()->error.find("code")->as_string() == CALIPER_NET_ERR_BAD_DATA_VIEW);
    }

    // Audio viewer subscribes with {} and receives bit-exact PCM forwarded verbatim.
    {
        wire::Subscribe s;
        s.request_id = 3;
        s.sub = 2;
        s.view = "speech";
        s.data_view = Json::object();
        audio_viewer.send(s);
        auto find_speech_sub = [&]() -> const wire::Subscribe* {
            for (auto it = producer.inbox.rbegin(); it != producer.inbox.rend(); ++it) {
                if (auto* sub = std::get_if<wire::Subscribe>(&it->msg); sub && sub->view == "speech") return sub;
            }
            return nullptr;
        };
        REQUIRE(pump_until({&producer, &audio_viewer}, [&] { return find_speech_sub() != nullptr; }));
        const wire::Subscribe* up = find_speech_sub();
        const uint32_t upstream_sub = up->sub;
        wire::ViewReply ok_rep;
        ok_rep.request_id = up->request_id;
        ok_rep.sub = upstream_sub;
        ok_rep.view = "speech";
        ok_rep.data_view = Json::object();
        producer.send(ok_rep);

        std::vector<float> pcm(32);
        for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = std::sin(static_cast<float>(i) * 0.25f);
        wire::Snapshot snap;
        snap.sub = upstream_sub;
        snap.view = "speech";
        snap.seq = 1;
        snap.stamp_ns = 12345;
        snap.kind = CALIPER_NET_KIND_AUDIO;
        snap.sample_rate = 48000;
        snap.stats = {-1.0, 1.0, 0.707};
        snap.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {16, 2},
                                       reinterpret_cast<const uint8_t*>(pcm.data()), pcm.size() * sizeof(float));
        producer.send(snap);

        REQUIRE(pump_until({&producer, &audio_viewer}, [&] { return audio_viewer.last<wire::Snapshot>() != nullptr; }));
        const auto* got = audio_viewer.last<wire::Snapshot>();
        CHECK(got->sub == 2);
        CHECK(got->kind == CALIPER_NET_KIND_AUDIO);
        CHECK(got->sample_rate == 48000);
        CHECK(got->data.shape == std::vector<int64_t>{16, 2});
        REQUIRE(got->data.size == pcm.size() * sizeof(float));
        CHECK(std::memcmp(got->data.data, pcm.data(), got->data.size) == 0);
    }

    // Producer without "audio" capability cannot advertise kind 9 views even when hub allow_audio=true.
    {
        Json plain_ident = wire::Identity{"prod-no-audio-cap", "no_audio.py", 103, 1}.to_json();
        WsPeer plain_producer(CALIPER_NET_ROLE_PRODUCER, {CALIPER_NET_CAP_TIMELINES}, plain_ident);
        WsPeer viewer2(CALIPER_NET_ROLE_VIEWER, {CALIPER_NET_CAP_AUDIO, CALIPER_NET_CAP_TIMELINES});
        REQUIRE(plain_producer.connect(runner.url()));
        REQUIRE(viewer2.connect(runner.url()));
        REQUIRE(pump_until({&plain_producer, &viewer2},
                           [&] { return plain_producer.welcomed && viewer2.welcomed; }));

        wire::Views pv;
        pv.views.push(make_series_view_entry(1, "loss"));
        pv.views.push(make_audio_view_entry(2, "speech", 16, 2, 48000));
        plain_producer.send(pv);

        wire::Attach pa;
        pa.session = "prod-no-audio-cap";
        viewer2.send(pa);
        // The viewer can receive the default producer's catalog before the explicit attachment.
        REQUIRE(pump_until({&plain_producer, &viewer2}, [&] {
            const auto* catalog = viewer2.last<wire::Views>();
            return catalog && catalog->session == pa.session && catalog->views.size() > 0;
        }));
        REQUIRE(viewer2.last<wire::Views>()->views.size() == 1);
        CHECK(viewer2.last<wire::Views>()->views.at(0).find("name")->as_string() == "loss");

        wire::Subscribe sub;
        sub.request_id = 10;
        sub.sub = 1;
        sub.view = "speech";
        sub.data_view = Json::object();
        viewer2.send(sub);
        REQUIRE(pump_until({&plain_producer, &viewer2}, [&] { return viewer2.last<wire::ViewReply>() != nullptr; }));
        CHECK(viewer2.last<wire::ViewReply>()->error.find("code")->as_string() == CALIPER_NET_ERR_UNKNOWN_VIEW);
    }
}

TEST_CASE("audio NetSender: capability gating, without_audio, and 26-arg publish overload") {
    // 1. Static without_audio helper.
    Json mixed = Json::array();
    mixed.push(make_series_view_entry(1, "loss"));
    mixed.push(make_audio_view_entry(2, "speech", 16, 2, 48000));
    const Json stripped = caliper_net::NetSender::without_audio(mixed);
    REQUIRE(stripped.is_array());
    REQUIRE(stripped.size() == 1);
    CHECK(stripped.at(0).find("name")->as_string() == "loss");

    const std::string tok = "net_sender_audio_tok-0123456789ab";
    const std::string ident = wire::Identity{"ns-audio", "ns.py", 200, 1}.to_json().dump();
    Json sw = Json::object();
    sw.set("name", "test");
    sw.set("version", "0");

    // 2. Default disabled: WELCOME omits "audio" and VIEWS strips kind 9.
    {
        caliper_net::NetSender ns(0, tok, "", ident, sw.dump(), {}, 16, CALIPER_NET_SERIES_RETAIN_MIN,
                                  CALIPER_NET_HANDSHAKE_TIMEOUT_MS, CALIPER_NET_PING_INTERVAL_MS,
                                  CALIPER_NET_IDLE_TIMEOUT_MS);
        ns.set_views_json(mixed, {});
        const std::string url = "ws://127.0.0.1:" + std::to_string(ns.port()) + CALIPER_NET_PATH + "?" +
                                CALIPER_NET_TOKEN_PARAM + "=" + tok;
        WsPeer viewer(CALIPER_NET_ROLE_VIEWER, {CALIPER_NET_CAP_AUDIO, CALIPER_NET_CAP_TIMELINES});
        REQUIRE(viewer.connect(url));
        REQUIRE(pump_until({&viewer}, [&] { return viewer.welcomed && viewer.last<wire::Views>() != nullptr; }));
        CHECK_FALSE(has_cap(viewer.welcome.capabilities, CALIPER_NET_CAP_AUDIO));
        REQUIRE(viewer.last<wire::Views>()->views.size() == 1);
        CHECK(viewer.last<wire::Views>()->views.at(0).find("name")->as_string() == "loss");
        ns.close();
    }

    // 3. Enabled: audio peer receives kind 9 + 26-arg publish; plain peer gets stripped views and sub_open refusal.
    {
        caliper_net::NetSender ns(0, tok, "", ident, sw.dump(), {}, 16, CALIPER_NET_SERIES_RETAIN_MIN,
                                  CALIPER_NET_HANDSHAKE_TIMEOUT_MS, CALIPER_NET_PING_INTERVAL_MS,
                                  CALIPER_NET_IDLE_TIMEOUT_MS);
        ns.enable_audio(true);
        ns.set_views_json(mixed, {});
        const std::string url = "ws://127.0.0.1:" + std::to_string(ns.port()) + CALIPER_NET_PATH + "?" +
                                CALIPER_NET_TOKEN_PARAM + "=" + tok;
        WsPeer audio_v(CALIPER_NET_ROLE_VIEWER, {CALIPER_NET_CAP_AUDIO, CALIPER_NET_CAP_TIMELINES});
        WsPeer plain_v(CALIPER_NET_ROLE_VIEWER, {CALIPER_NET_CAP_TIMELINES});
        REQUIRE(audio_v.connect(url));
        REQUIRE(plain_v.connect(url));
        REQUIRE(pump_until({&audio_v, &plain_v}, [&] {
            return audio_v.welcomed && plain_v.welcomed && audio_v.last<wire::Views>() != nullptr &&
                   plain_v.last<wire::Views>() != nullptr;
        }));
        CHECK(has_cap(audio_v.welcome.capabilities, CALIPER_NET_CAP_AUDIO));
        CHECK(audio_v.last<wire::Views>()->views.size() == 2);
        CHECK(plain_v.last<wire::Views>()->views.size() == 1);

        // Drain opened control events to find conn ids.
        caliper_net::ConnId audio_conn = 0;
        caliper_net::ConnId plain_conn = 0;
        for (const auto& ctl : ns.wait_control(100)) {
            if (ctl.kind != "opened") continue;
            Json j;
            std::string perr;
            if (Json::parse(reinterpret_cast<const char*>(ctl.frame.data()), ctl.frame.size(), &j, &perr)) {
                if (j.find("audio") && j.find("audio")->as_bool()) audio_conn = ctl.conn;
                else plain_conn = ctl.conn;
            }
        }
        REQUIRE(audio_conn != 0);
        REQUIRE(plain_conn != 0);

        CHECK_FALSE(ns.sub_open_json(plain_conn, 1, "speech", CALIPER_NET_KIND_AUDIO, 1, Json::object(), 60.0, -1));
        CHECK_FALSE(ns.sub_open_json(audio_conn, 1, "speech", CALIPER_NET_KIND_AUDIO, 1,
                                     [&] { Json d = Json::object(); d.set("source", "samples"); return d; }(), 60.0, -1));
        REQUIRE(ns.sub_open_json(audio_conn, 1, "speech", CALIPER_NET_KIND_AUDIO, 1, Json::object(), 60.0, -1));

        std::vector<float> pcm = {-0.25f, 0.25f, -0.5f, 0.5f, 0.0f, 1.0f, -1.0f, 0.0f};
        const std::vector<int64_t> shape = {4, 2};
        ns.publish(1, "speech", 1, 5000, CALIPER_NET_KIND_AUDIO, "[]", "", 0, 0, 0.0, 1.0, 0, 0, -1, -1,
                   CALIPER_NET_DTYPE_F32, shape, reinterpret_cast<uint64_t>(pcm.data()),
                   pcm.size() * sizeof(float), 0, 0, "", true, 7, 123456, 48000);

        REQUIRE(pump_until({&audio_v}, [&] { return audio_v.last<wire::Snapshot>() != nullptr; }));
        const auto* got = audio_v.last<wire::Snapshot>();
        CHECK(got->kind == CALIPER_NET_KIND_AUDIO);
        CHECK(got->sample_rate == 48000);
        CHECK(got->data.shape == std::vector<int64_t>{4, 2});
        REQUIRE(got->data.size == pcm.size() * sizeof(float));
        CHECK(std::memcmp(got->data.data, pcm.data(), got->data.size) == 0);
        REQUIRE(got->stats.size() == 3);
        CHECK(got->stats[0] == doctest::Approx(-1.0));
        CHECK(got->stats[1] == doctest::Approx(1.0));
        ns.close();
    }
}

TEST_CASE("audio HTTP: Condition 4 off-by-default 404 and POST /v0/session audio flag") {
    caliper_test::ScopedEnv env(caliper_env::kAudio, nullptr);
    CHECK_FALSE(caliper_audio::enabled());

    const std::string kApiTok = "audio_api_token-0123456789abcdef";
    const std::string kViewer = "audio_viewer_tk-0123456789abcdef";

    caliper_api::Options opt;
    opt.port = 0;
    opt.token = kApiTok;
    opt.viewer_token = kViewer;
    opt.now_ms = [] { return uint64_t{0}; };   // Keep the launch clock fixed until the page opens.
    opt.blueprint_page_html = "<html>audio</html>";
    opt.lookup_audio = [](const std::string&, int64_t) -> caliper_api::AudioLookupResult {
        caliper_api::AudioLookupResult res;
        res.status = 200;
        res.clip.sample_rate = 48000;
        res.clip.channels = 1;
        res.clip.frames = 4;
        res.clip.step = 1;
        res.clip.pcm_bytes.resize(16, 0);
        return res;
    };

    caliper_api::Server srv(std::move(opt));
    std::string err;
    REQUIRE_MESSAGE(srv.start(&err), err);
    const std::string launch = srv.issue_launch_code();
    const uint16_t port = srv.port();

    // Off by default: POST /v0/session omits "audio", /v0/audio returns 404 before method/auth.
    {
        const HttpResp r = http_req(port, "POST", "/v0/session",
                                    "Authorization: Bearer " + kViewer + "\r\nContent-Length: 0\r\n");
        REQUIRE(r.status == 200);
        Json j;
        REQUIRE(Json::parse(r.body.data(), r.body.size(), &j, &err));
        CHECK(j.find("audio") == nullptr);
    }
    {
        const HttpResp r = http_req(port, "POST", "/v0/session",
                                    "Authorization: Bearer " + launch + "\r\nContent-Length: 0\r\n");
        REQUIRE(r.status == 200);
        Json j;
        REQUIRE(Json::parse(r.body.data(), r.body.size(), &j, &err));
        CHECK(j.find("audio") == nullptr);
        const std::string ui_tok = j.find("token")->as_string();

        CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=1",
                       "Authorization: Bearer " + ui_tok + "\r\n").status == 404);
        CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=1").status == 404);
        CHECK(http_req(port, "POST", "/v0/audio?source=speech&step=1").status == 404);
    }

    // Explicit "0" stays off.
    env.set("0");
    CHECK_FALSE(caliper_audio::enabled());
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=1",
                   "Authorization: Bearer " + kViewer + "\r\n").status == 404);

    // Setting env var to "1" enables "audio": true in POST /v0/session and serves /v0/audio.
    env.set("1");
    CHECK(caliper_audio::enabled());
    {
        const HttpResp r = http_req(port, "POST", "/v0/session",
                                    "Authorization: Bearer " + kViewer + "\r\nContent-Length: 0\r\n");
        REQUIRE(r.status == 200);
        Json j;
        REQUIRE(Json::parse(r.body.data(), r.body.size(), &j, &err));
        REQUIRE(j.find("audio") != nullptr);
        CHECK(j.find("audio")->as_bool() == true);
    }
    {
        const std::string launch2 = srv.issue_launch_code();
        const HttpResp r = http_req(port, "POST", "/v0/session",
                                    "Authorization: Bearer " + launch2 + "\r\nContent-Length: 0\r\n");
        REQUIRE(r.status == 200);
        Json j;
        REQUIRE(Json::parse(r.body.data(), r.body.size(), &j, &err));
        REQUIRE(j.find("audio") != nullptr);
        CHECK(j.find("audio")->as_bool() == true);
    }
    srv.stop();
}

TEST_CASE("audio HTTP: Condition 4 all 10 security stages on GET /v0/audio") {
    caliper_test::ScopedEnv env(caliper_env::kAudio, nullptr);
    env.set("1");

    const std::string kApiTok = "audio_sec_api_tk-0123456789abcde";
    const std::string kMcpTok = "audio_sec_mcp_tk-0123456789abcde";
    const std::string kViewer = "audio_sec_viewer-0123456789abcde";

    std::vector<float> pcm(32);
    for (size_t i = 0; i < pcm.size(); ++i) {
        pcm[i] = static_cast<float>(i) * 0.03125f - 0.5f;
    }

    caliper_api::Options opt;
    opt.port = 0;
    opt.token = kApiTok;
    opt.mcp_token = kMcpTok;
    opt.viewer_token = kViewer;
    opt.now_ms = [] { return uint64_t{0}; };   // Check the scope of the code before it expires.
    opt.blueprint_page_html = "<html>sec</html>";
    opt.lookup_audio = [pcm](const std::string& source, int64_t step) -> caliper_api::AudioLookupResult {
        caliper_api::AudioLookupResult res;
        if (source == "oversize" && step == 1) {
            res.status = 413;
            res.error = "audio clip exceeds maximum byte limit";
            return res;
        }
        if (source == "speech" && step == 10) {
            res.status = 200;
            res.clip.sample_rate = 48000;
            res.clip.channels = 2;
            res.clip.frames = 16;
            res.clip.step = 10;
            res.clip.pcm_bytes.resize(pcm.size() * sizeof(float));
            std::memcpy(res.clip.pcm_bytes.data(), pcm.data(), res.clip.pcm_bytes.size());
            return res;
        }
        // "heatmap" (non-audio) or missing source or missing step -> 404.
        res.status = 404;
        res.error = "audio clip not found";
        return res;
    };

    caliper_api::Server srv(std::move(opt));
    std::string err;
    REQUIRE_MESSAGE(srv.start(&err), err);
    const uint16_t port = srv.port();
    const std::string agent_token = srv.issue_token("agent", "chat");
    REQUIRE_FALSE(agent_token.empty());

    // First test unused launch code scope -> 403 before exchanging it.
    const std::string launch_code = srv.issue_launch_code();
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10",
                   "Authorization: Bearer " + launch_code + "\r\n").status == 403);

    // Exchange launch_code -> ui_token + asset_token; launch_code becomes "used".
    const HttpResp ex = http_req(port, "POST", "/v0/session",
                                 "Authorization: Bearer " + launch_code + "\r\nContent-Length: 0\r\n");
    REQUIRE(ex.status == 200);
    Json exj;
    REQUIRE(Json::parse(ex.body.data(), ex.body.size(), &exj, &err));
    const std::string ui_token = exj.find("token")->as_string();
    const std::string asset_token = exj.find("asset_token")->as_string();
    const std::string ui_auth = "Authorization: Bearer " + ui_token + "\r\n";

    // Stage 1: Host check (403 on bad Host / DNS rebinding).
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10", ui_auth, "evil.example:80").status == 403);

    // Stage 2: Origin check (403 on cross-origin and cross-port loopback for ui token).
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10",
                   ui_auth + "Origin: https://evil.example\r\n").status == 403);
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10",
                   ui_auth + "Origin: http://127.0.0.1:" + std::to_string(port == 65535 ? 1 : port + 1) + "\r\n")
              .status == 403);
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10",
                   ui_auth + "Origin: http://127.0.0.1:" + std::to_string(port) + "\r\n")
              .status == 200);

    // Stage 3: Method check (GET only; 405 with Allow: GET).
    for (const char* method : {"POST", "PUT", "DELETE"}) {
        CAPTURE(method);
        const HttpResp r = http_req(port, method, "/v0/audio?source=speech&step=10", ui_auth);
        CHECK(r.status == 405);
        CHECK(r.headers.count("allow") == 1);
        if (r.headers.count("allow")) CHECK(r.headers.at("allow") == "GET");
    }

    // Stage 4: Bearer auth only (query_ok = false -> ?token= rejected with 401; missing/wrong/used -> 401).
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10").status == 401);
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10",
                   "Authorization: Bearer wrong_token_0123456789abcdef\r\n").status == 401);
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10&token=" + ui_token).status == 401);
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10&token=" + kViewer).status == 401);
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10",
                   "Authorization: Bearer " + launch_code + "\r\n").status == 401);

    // Stage 5: Scope check (launch, asset, api, mcp, agent -> 403; ui, viewer -> 200).
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10",
                   "Authorization: Bearer " + asset_token + "\r\n").status == 403);
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10",
                   "Authorization: Bearer " + kApiTok + "\r\n").status == 403);
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10",
                   "Authorization: Bearer " + kMcpTok + "\r\n").status == 403);
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10",
                   "Authorization: Bearer " + agent_token + "\r\n").status == 403);
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10", ui_auth).status == 200);
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10",
                   "Authorization: Bearer " + kViewer + "\r\n").status == 200);

    // Stage 6: Zero request body and duplicate header rejection (413 on non-zero body / TE, 400 on duplicates).
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10",
                   ui_auth + "Content-Length: 4\r\n", {}, "abcd").status == 413);
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10",
                   ui_auth + "Transfer-Encoding: chunked\r\n", {}, "0\r\n\r\n").status == 413);
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10",
                   ui_auth + "Content-Length: 0\r\nContent-Length: 16\r\n").status == 400);
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10",
                   ui_auth + "Content-Length: 0\r\nContent-Length: 0\r\n").status == 400);
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10",
                   ui_auth + "Authorization: Bearer " + kViewer + "\r\n").status == 400);
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=10",
                   ui_auth + "Authorization: Bearer wrong_token_0123456789abcdef\r\n").status == 400);

    // Stage 7: Strict source and step query validation (400).
    const std::string long_src(CALIPER_NET_TENSOR_NAME_MAX + 1, 'a');
    const std::vector<std::string> bad_targets = {
        "/v0/audio",
        "/v0/audio?step=10",
        "/v0/audio?source=&step=10",
        "/v0/audio?source=speech&source=speech&step=10",
        "/v0/audio?source=sp%00ech&step=10",
        "/v0/audio?source=%FF%FE&step=10",
        "/v0/audio?source=" + long_src + "&step=10",
        "/v0/audio?source=speech",
        "/v0/audio?source=speech&step=",
        "/v0/audio?source=speech&step=10&step=10",
        "/v0/audio?source=speech&step=-1",
        "/v0/audio?source=speech&step=+10",
        "/v0/audio?source=speech&step=10abc",
        "/v0/audio?source=speech&step=9223372036854775808",
    };
    for (const auto& tgt : bad_targets) {
        CAPTURE(tgt);
        CHECK(http_req(port, "GET", tgt, ui_auth).status == 400);
    }

    // Stage 8: Lookup misses and non-audio tensors return 404.
    CHECK(http_req(port, "GET", "/v0/audio?source=missing&step=10", ui_auth).status == 404);
    CHECK(http_req(port, "GET", "/v0/audio?source=speech&step=11", ui_auth).status == 404);
    CHECK(http_req(port, "GET", "/v0/audio?source=heatmap&step=10", ui_auth).status == 404);

    // Stage 9: Oversize payload refused with 413.
    CHECK(http_req(port, "GET", "/v0/audio?source=oversize&step=1", ui_auth).status == 413);

    // Stage 10: 200 OK binary float32 PCM + required response headers.
    {
        const HttpResp r = http_req(port, "GET", "/v0/audio?source=speech&step=10", ui_auth);
        REQUIRE(r.status == 200);
        CHECK(r.headers.at("content-type") == "application/octet-stream");
        CHECK(r.headers.at("cache-control") == "no-store");
        CHECK(r.headers.at("x-content-type-options") == "nosniff");
        CHECK(r.headers.at("x-caliper-sample-rate") == "48000");
        CHECK(r.headers.at("x-caliper-channels") == "2");
        CHECK(r.headers.at("x-caliper-frames") == "16");
        CHECK(r.headers.at("x-caliper-step") == "10");
        REQUIRE(r.body.size() == pcm.size() * sizeof(float));
        CHECK(std::memcmp(r.body.data(), pcm.data(), r.body.size()) == 0);
    }

    srv.stop();
}

}  // TEST_SUITE("audio")
