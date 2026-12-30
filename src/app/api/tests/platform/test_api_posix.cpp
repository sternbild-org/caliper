// Caliper API v0 (src/app/api/api_server.h). The routes, the token and the
// checks of a plain request as functions; the server in ONE process on
// 127.0.0.1 with a fake frame thread; and, when the ctest entry
// caliper_cli_api names the executable, `caliper shot --api` as a process,
// which is the app's windowless mode: every endpoint, a capture that is a PNG
// of the shot's size, the stream's handshake, and a clean stop on SIGTERM.
// Nothing here opens a window.
#include <doctest/doctest.h>

#include "app/api/api_server.h"
#include "app/api/window_captures.h"
#include "caliper/abi.h"
#include "caliper/live_net.h"
#include "protocol/env_gen.h"
#include "protocol/net/json.h"
#include "protocol/net/wire.h"
#include "protocol/net/ws.h"
#include "protocol/net/ws_client.h"
#include "../../../../../tests/support/api_start.h"
#include "../../../../../tests/support/app_renderer.h"
#include "../../../../../tests/support/mcp_connection.h"
#include "../../../../../tests/support/platform/test_proc_posix.h"
#include "../../../../../tests/support/test_temp.h"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include <stb_image.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "fixtures.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

namespace fs = std::filesystem;
namespace wire = caliper_net::wire;
using caliper_api::Route;
using caliper_net::HttpRequest;
using caliper_net::Json;

namespace {

const std::string kToken = "api_test_token-0123456789abcdef";

HttpRequest req(const std::string& method, const std::string& target,
                std::vector<std::pair<std::string, std::string>> headers = {}) {
    HttpRequest r;
    r.method = method;
    r.target = target;
    const size_t q = target.find('?');
    r.path = target.substr(0, q);
    r.query = q == std::string::npos ? std::string() : target.substr(q + 1);
    for (const auto& h : headers) {
        if (h.first == "origin") {
            r.has_origin = true;
            r.origin = h.second;
        }
        if (h.first == "host") r.host = h.second;
    }
    r.headers = std::move(headers);
    return r;
}

// ---- raw HTTP -----------------------------------------------------------------------------
struct Response {
    int status = 0;
    std::map<std::string, std::string> headers;   // names lower-cased
    std::string body;
};

Response parse_response(const std::string& raw) {
    Response r;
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
        for (char& ch : name) ch = (char)std::tolower((unsigned char)ch);
        size_t v = c + 1;
        while (v < line.size() && line[v] == ' ') ++v;
        r.headers[name] = line.substr(v);
    }
    r.body = raw.substr(end + 4);
    return r;
}

int open_socket(uint16_t port) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (::connect(fd, (sockaddr*)&a, sizeof a) != 0) {
        ::close(fd);
        return (int)-1;
    }
    return fd;
}

// True when a read on `fd` would not block: an answer, EOF or an error is there.
bool sock_readable(int fd) {
    if (fd == (int)-1) return true;   // a socket that did not open has no answer to wait for
    pollfd p{fd, POLLIN, 0};
    return ::poll(&p, 1, 0) > 0;
}

std::string read_all(int fd) {
    std::string out;
    char buf[65536];
    for (;;) {
        const int r = (int)::recv(fd, buf, sizeof buf, 0);
        if (r <= 0) break;
        out.append(buf, (size_t)r);
    }
    return out;
}

// One request; `host` replaces the Host header, `extra` ends with "\r\n" per
// line, and `body` follows the head as it is.
Response http(uint16_t port, const std::string& method, const std::string& target,
              const std::string& extra = {}, const std::string& host = {}, const std::string& body = {}) {
    const int fd = open_socket(port);
    if (fd == (int)-1) return {};
    const std::string h = host.empty() ? "127.0.0.1:" + std::to_string(port) : host;
    const std::string request = method + " " + target + " HTTP/1.1\r\nHost: " + h + "\r\n" + extra + "\r\n" + body;
    ::send(fd, request.data(), (int)request.size(), 0);
    const std::string raw = read_all(fd);
    ::close(fd);
    return parse_response(raw);
}

std::string bearer(const std::string& token = kToken) { return "Authorization: Bearer " + token + "\r\n"; }

Json parse_json(const std::string& text) {
    Json j;
    std::string err;
    const bool ok = Json::parse(text.data(), text.size(), &j, &err);
    REQUIRE_MESSAGE(ok, std::string(err + ": " + text));
    return j;
}

// ---- a viewer's handshake on the stream ------------------------------------------------------
// HELLO as a viewer; true once WELCOME arrives, with its role in *role.
bool viewer_handshake(const std::string& url, std::string* role, std::string* why) {
    caliper_net::Client c;
    if (!c.connect(url, why)) return false;
    bool open = false;
    // The wait ends with WELCOME, or with a close of the connection.
    for (;;) {
        for (auto& e : c.poll(10)) {
            using T = caliper_net::Event::Type;
            if (e.type == T::Closed) {
                *why = "closed: " + std::to_string(e.http_status ? e.http_status : e.code) + " " + e.reason;
                return false;
            }
            if (e.type == T::Open && !open) {
                open = true;
                wire::Hello h;
                h.role = CALIPER_NET_ROLE_VIEWER;
                std::vector<uint8_t> b;
                REQUIRE(wire::encode(h, &b));
                c.send(b.data(), b.size());
            }
            if (e.type == T::Message) {
                wire::Message m;
                if (!wire::decode(e.data.data(), e.data.size(), &m).ok()) continue;
                if (auto* w = std::get_if<wire::Welcome>(&m)) {
                    *role = w->role;
                    c.close();
                    return true;
                }
            }
        }
    }
}

// A producer that streams one 8 x 8 heatmap view, "heat", into the app's hub:
// it answers SUBSCRIBE and sends a snapshot every 30 ms for each open
// subscription. Pumped from the test thread.
struct TinyProducer {
    caliper_net::Client c;
    bool open = false, welcomed = false, closed = false;
    std::string script = "tiny.py", view = "heat";
    int subscribes = 0;
    std::map<uint32_t, Json> subs;   // sub -> resolved data view
    uint64_t seq = 0;
    std::chrono::steady_clock::time_point next = std::chrono::steady_clock::now();

    bool connect(const std::string& url) {
        std::string err;
        return c.connect(url, &err);
    }
    void send(const wire::Message& m) {
        std::vector<uint8_t> b;
        REQUIRE(wire::encode(m, &b));
        c.send(b.data(), b.size());
    }
    void pump(int ms) {
        for (auto& e : c.poll(ms)) {
            using T = caliper_net::Event::Type;
            if (e.type == T::Open && !open) {
                open = true;
                wire::Hello h;
                h.role = CALIPER_NET_ROLE_PRODUCER;
                h.session = wire::Identity{"tiny-producer", script, 7, 1}.to_json();
                send(h);
            }
            if (e.type == T::Closed) closed = true;
            if (e.type != T::Message) continue;
            wire::Message m;
            if (!wire::decode(e.data.data(), e.data.size(), &m).ok()) continue;
            if (std::holds_alternative<wire::Welcome>(m)) {
                welcomed = true;
                wire::Views v;
                Json views = Json::array(), heat = Json::object(), src = Json::object(), dims = Json::array();
                for (const char* d : {"rows", "cols"}) {
                    Json dim = Json::object();
                    dim.set("name", d);
                    dim.set("size", 8);
                    dims.push(dim);
                }
                src.set("name", "w");
                src.set("dims", dims);
                Json sources = Json::array();
                sources.push(src);
                heat.set("id", 1);
                heat.set("name", view);
                heat.set("kind", (int)CALIPER_NET_KIND_HEATMAP);
                heat.set("sources", sources);
                views.push(heat);
                v.views = views;
                send(v);
            } else if (auto* s = std::get_if<wire::Subscribe>(&m)) {
                ++subscribes;
                wire::ViewReply r;
                r.request_id = s->request_id;
                r.sub = s->sub;
                r.view = s->view;
                Json dv = Json::object();
                dv.set("source", "w");
                r.data_view = dv;
                subs[s->sub] = dv;
                send(r);
            } else if (auto* u = std::get_if<wire::Unsubscribe>(&m)) {
                subs.erase(u->sub);
            } else if (auto* pi = std::get_if<wire::Ping>(&m)) {
                send(wire::Pong{pi->nonce});
            }
        }
        if (std::chrono::steady_clock::now() < next || subs.empty()) return;
        next = std::chrono::steady_clock::now() + std::chrono::milliseconds(30);
        std::vector<float> data(64);
        ++seq;
        for (size_t i = 0; i < data.size(); ++i) data[i] = (float)((i + seq) % 9);
        for (const auto& kv : subs) {
            wire::Snapshot s;
            s.sub = kv.first;
            s.view = view;
            s.seq = seq;
            s.kind = CALIPER_NET_KIND_HEATMAP;
            s.data_view = kv.second;
            s.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {8, 8}, data.data(), data.size() * 4);
            s.flags = CALIPER_NET_SNAP_AUTO_VMIN | CALIPER_NET_SNAP_AUTO_VMAX;
            s.stats = {0.0, 8.0};
            send(s);
        }
    }
};

// ---- the server with a fake frame thread ------------------------------------------------
struct FakeApp {
    std::unique_ptr<caliper_api::Server> server;
    std::thread frame;
    std::atomic<bool> stop{false};
    std::atomic<bool> frames_on{true};   // false: the frame thread takes nothing

    explicit FakeApp(caliper_api::Options o = caliper_api::Options()) {
        o.port = 0;
        if (o.token.empty()) o.token = kToken;
        if (o.info_json.empty()) o.info_json = "{\"host\":\"0.6.0\"}";
        if (!o.encode_png)
            o.encode_png = [](const uint8_t* px, uint32_t w, uint32_t h, std::string* out) {
                *out = "PNG " + std::to_string(w) + "x" + std::to_string(h) + " " + std::to_string(px[0]);
                return true;
            };
        server = std::make_unique<caliper_api::Server>(std::move(o));
        std::string err;
        REQUIRE_MESSAGE(server->start(&err), err);
        frame = std::thread([this] {
            while (!stop.load()) {
                if (frames_on.load()) {
                    for (const caliper_api::Call& c : server->take()) {
                        using K = caliper_api::Call::Kind;
                        if (c.kind == K::Instruments) {
                            server->reply(c.ticket, 200, "{\"instruments\":[]}");
                        } else {
                            server->reply_capture(c.ticket, 2, 2, std::vector<uint8_t>(16, 7));
                        }
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        });
    }
    ~FakeApp() {
        stop.store(true);
        if (frame.joinable()) frame.join();
        server->stop();
    }
    uint16_t port() const { return server->port(); }
};

// A new folder of this run's own (../../../../tests/support/test_temp.h), removed when the case ends.
struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& name) : path(caliper_test::unique_temp_path("caliper-api-" + name)) {
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string str(const std::string& sub) const { return (path / sub).string(); }
};

}  // namespace

// ---- routing, the token and the checks --------------------------------------------------------

TEST_CASE("api: the routes of v0 and the method each takes") {
    CHECK(caliper_api::route("GET", "/v0/info").route == Route::Info);
    CHECK(caliper_api::route("GET", "/v0/instruments").route == Route::Instruments);
    CHECK(caliper_api::route("GET", "/v0/capture.png").route == Route::Capture);
    CHECK(caliper_api::route("GET", "/v3/stream").route == Route::Stream);
    CHECK(caliper_api::route("GET", "/v0/stream").route == Route::Stream);
    auto launch = caliper_api::route("POST", "/v0/instruments/ai.caliperapp.hello-world/launch");
    CHECK(launch.route == Route::Launch);
    CHECK(launch.method_ok);
    CHECK(launch.instrument_id == "ai.caliperapp.hello-world");
    auto wrong = caliper_api::route("GET", "/v0/instruments/x/launch");
    CHECK(wrong.route == Route::Launch);
    CHECK_FALSE(wrong.method_ok);
    CHECK(std::string(wrong.allow) == "POST");
    CHECK_FALSE(caliper_api::route("POST", "/v0/info").method_ok);
    CHECK_FALSE(caliper_api::route("HEAD", "/v0/capture.png").method_ok);
    for (const char* none : {"/", "/v0", "/v0/", "/v0/info/", "/v1/info", "/v3/stream/", "/v3/", "/v0/instruments/",
                             "/v0/instruments//launch", "/v0/instruments/a/b/launch", "/v0/instruments/x/launch/",
                             "/v0/instruments/x", "/V0/info", "/v0/capture", "/index.html"}) {
        CAPTURE(none);
        CHECK(caliper_api::route("GET", none).route == Route::None);
        CHECK(caliper_api::route("POST", none).route == Route::None);
    }
}

TEST_CASE("api: an instrument id in the path is 1 to 128 characters of lowercase [a-z0-9.-] in non-empty segments") {
    CHECK(caliper_api::plausible_instrument_id("ai.caliperapp.hello-world"));
    CHECK(caliper_api::plausible_instrument_id("ai.caliperapp.mnist"));
    CHECK(caliper_api::plausible_instrument_id("com.example.my-viewer-2"));
    CHECK(caliper_api::plausible_instrument_id(std::string(128, 'a')));
    for (const std::string bad : {std::string(), std::string(129, 'a'), std::string("a%2Fb"),
                                  std::string("a b"), std::string("a\\b"), std::string("a:b"),
                                  std::string("caf\xc3\xa9"), std::string("Com.Example.Viewer"),
                                  std::string("com.example.my_viewer"), std::string(".."),
                                  std::string(".a"), std::string("a."), std::string("a..b")}) {
        CAPTURE(bad);
        CHECK_FALSE(caliper_api::plausible_instrument_id(bad));
    }
}

TEST_CASE("api: the token travels in the Authorization header, or in the query of a GET") {
    using caliper_api::token_ok;
    CHECK(token_ok(req("GET", "/v0/info", {{"authorization", "Bearer " + kToken}}), kToken, true));
    CHECK(token_ok(req("POST", "/v0/info", {{"authorization", "bearer  " + kToken + " "}}), kToken, false));
    CHECK(token_ok(req("GET", "/v0/info?token=" + kToken), kToken, true));
    CHECK_FALSE(token_ok(req("POST", "/v0/info?token=" + kToken), kToken, false));
    CHECK_FALSE(token_ok(req("GET", "/v0/info"), kToken, true));
    CHECK_FALSE(token_ok(req("GET", "/v0/info", {{"authorization", "Bearer " + kToken + "x"}}), kToken, true));
    CHECK_FALSE(token_ok(req("GET", "/v0/info", {{"authorization", "Basic " + kToken}}), kToken, true));
    CHECK_FALSE(token_ok(req("GET", "/v0/info", {{"authorization", kToken}}), kToken, true));
    CHECK_FALSE(token_ok(req("GET", "/v0/info", {{"authorization", "Bearer"}}), kToken, true));
    // A wrong header is not rescued by a right query parameter.
    CHECK_FALSE(token_ok(req("GET", "/v0/info?token=" + kToken, {{"authorization", "Bearer nope"}}), kToken, true));
    CHECK_FALSE(token_ok(req("GET", "/v0/info?token="), kToken, true));
    CHECK_FALSE(token_ok(req("GET", "/v0/info?token=" + kToken), "", true));
}

TEST_CASE("api: a plain request is checked for Origin, route, method, token, body and id, in order") {
    using caliper_api::check;
    const auto auth = std::make_pair(std::string("authorization"), "Bearer " + kToken);
    CHECK(check(req("GET", "/v0/info", {auth}), kToken).status == 0);
    CHECK(check(req("GET", "/v0/info", {auth, {"origin", "http://localhost:8888"}}), kToken).status == 0);
    CHECK(check(req("GET", "/v0/info", {auth, {"origin", "null"}}), kToken).status == 0);
    CHECK(check(req("GET", "/nope", {{"origin", "https://evil.example"}}), kToken).status == 403);
    CHECK(check(req("GET", "/v0/info", {auth, {"origin", "http://127.0.0.1.evil.example"}}), kToken).status == 403);
    CHECK(check(req("GET", "/nope"), kToken).status == 404);
    CHECK(check(req("POST", "/v0/info"), kToken).status == 405);
    CHECK(check(req("GET", "/v0/info"), kToken).status == 401);
    CHECK(check(req("POST", "/v0/instruments/x/launch?token=" + kToken), kToken).status == 401);
    CHECK(check(req("POST", "/v0/instruments/x/launch", {auth, {"content-length", "4"}}), kToken).status == 413);
    CHECK(check(req("POST", "/v0/instruments/x/launch", {auth, {"transfer-encoding", "chunked"}}), kToken).status == 413);
    CHECK(check(req("POST", "/v0/instruments/x/launch", {auth, {"content-length", "0"}}), kToken).status == 0);
    CHECK(check(req("POST", "/v0/instruments/a%2Fb/launch", {auth}), kToken).status == 400);
    const caliper_api::Verdict ok = check(req("POST", "/v0/instruments/x.y/launch", {auth}), kToken);
    CHECK(ok.status == 0);
    CHECK(ok.routed.instrument_id == "x.y");
}

// ---- the server in this process ----------------------------------------------------------------

TEST_CASE("api: the server answers every endpoint, through the frame thread where it must") {
    FakeApp app;
    const uint16_t port = app.port();
    REQUIRE(port != 0);
    CHECK(app.server->base_url() == "http://127.0.0.1:" + std::to_string(port) + "/v0");
    CHECK(app.server->stream_url() == "ws://127.0.0.1:" + std::to_string(port) + "/v3/stream");

    Response info = http(port, "GET", "/v0/info", bearer());
    CHECK(info.status == 200);
    CHECK(info.body == "{\"host\":\"0.6.0\"}");
    CHECK(info.headers["content-type"] == "application/json");
    CHECK(info.headers["cache-control"] == "no-store");
    CHECK(info.headers["x-content-type-options"] == "nosniff");
    CHECK(http(port, "GET", "/v0/info?token=" + kToken).status == 200);

    Response instruments = http(port, "GET", "/v0/instruments", bearer());
    CHECK(instruments.status == 200);
    CHECK(instruments.body == "{\"instruments\":[]}");

    Response capture = http(port, "GET", "/v0/capture.png?token=" + kToken);
    CHECK(capture.status == 200);
    CHECK(capture.headers["content-type"] == "image/png");
    CHECK(capture.body == "PNG 2x2 7");

    // Refusals.
    Response anon = http(port, "GET", "/v0/info");
    CHECK(anon.status == 401);
    CHECK(anon.headers["www-authenticate"].rfind("Bearer", 0) == 0);
    CHECK(http(port, "GET", "/v0/info", bearer("api_test_token-0123456789abcdeX")).status == 401);
    Response post_query = http(port, "POST", "/v0/instruments/ai.caliperapp.hello-world/launch?token=" + kToken);
    CHECK(post_query.status == 401);
    Response method = http(port, "DELETE", "/v0/instruments", bearer());
    CHECK(method.status == 405);
    CHECK(method.headers["allow"] == "GET");
    CHECK(http(port, "GET", "/", bearer()).status == 404);
    CHECK(http(port, "GET", "/index.html", bearer()).status == 404);
    CHECK(http(port, "GET", "/v3/info?token=" + kToken).status == 404);
    CHECK(http(port, "POST", "/v0/instruments/ai.caliperapp.hello-world/launch", bearer() + "Content-Length: 2\r\n").status == 413);

    const caliper_api::Stats st = app.server->stats();
    CHECK(st.answered == 4);
    CHECK(st.pending == 0);
}

TEST_CASE("api: Host and Origin are refused on every path, the stream included") {
    FakeApp app;
    const uint16_t port = app.port();
    for (const char* target : {"/v0/info", "/v0/instruments", "/v0/capture.png", "/v3/stream?token=api_test_token-0123456789abcdef",
                               "/v0/stream?token=api_test_token-0123456789abcdef", "/v0/session"}) {
        CAPTURE(target);
        CHECK(http(port, "GET", target, bearer(), "evil.example:" + std::to_string(port)).status == 403);
        CHECK(http(port, "GET", target, bearer(), "127.0.0.1:1").status == 403);
        CHECK(http(port, "GET", target, bearer() + "Origin: https://evil.example\r\n").status == 403);
    }
    CHECK(http(port, "GET", "/v0/info", bearer(), "localhost:" + std::to_string(port)).status == 200);
}

TEST_CASE("api: /v3/stream, and /v0/stream as its alias, is wire protocol v3 with the app as the hub") {
    FakeApp app;
    for (const char* path : {"/v3/stream", "/v0/stream"}) {
        CAPTURE(path);
        const std::string base = "ws://127.0.0.1:" + std::to_string(app.port()) + path + "?token=";
        std::string role, why;
        REQUIRE_MESSAGE(viewer_handshake(base + kToken, &role, &why), why);
        CHECK(role == CALIPER_NET_ROLE_HUB);
        CHECK_FALSE(viewer_handshake(base + "api_test_token-0123456789abcdeX", &role, &why));
        CHECK(why.find("403") != std::string::npos);
        // A plain GET of the stream path is not an upgrade.
        CHECK(http(app.port(), "GET", std::string(path) + "?token=" + kToken).status == 426);
    }
    // Other paths under /v3/ are not the API's.
    CHECK(http(app.port(), "GET", "/v3/other", bearer()).status == 404);
}

namespace {

// Only the test thread calls take(). A later capture can expire before this thread takes any request.
caliper_api::Options frame_options() {
    caliper_api::Options o;
    o.port = 0;
    o.token = kToken;
    o.info_json = "{}";
    return o;
}

int send_request(uint16_t port, const std::string& request) {
    const int fd = open_socket(port);
    REQUIRE(fd != -1);
    const std::string bytes = request + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\n" + bearer() + "\r\n";
    REQUIRE(::send(fd, bytes.data(), bytes.size(), 0) == (ssize_t)bytes.size());
    return fd;
}

Response answer(int fd) {
    const Response r = parse_response(read_all(fd));
    ::close(fd);
    return r;
}

// A response or a close before admission also ends the wait.
void queued(caliper_api::Server& server, int fd, size_t count) {
    while (server.stats().pending < count && !sock_readable(fd)) std::this_thread::yield();
    REQUIRE(server.stats().pending == count);
}

}  // namespace

TEST_CASE("api: two lists fill the queue and unanswered captures expire") {
    auto o = frame_options();
    o.frame_timeout_ms = 300;
    o.max_pending = 2;
    caliper_api::Server server(o);
    std::string err;
    REQUIRE_MESSAGE(server.start(&err), err);
    const uint16_t port = server.port();
    const int a = send_request(port, "GET /v0/instruments");
    queued(server, a, 1);
    const int b = send_request(port, "GET /v0/instruments");
    queued(server, b, 2);
    Response busy = http(port, "GET", "/v0/instruments", bearer());
    CHECK(busy.status == 503);
    CHECK(busy.headers["retry-after"] == "1");
    CHECK(http(port, "GET", "/v0/info", bearer()).status == 200);
    for (const auto& call : server.take()) server.reply(call.ticket, 200, R"({"instruments":[]})");
    CHECK(answer(a).status == 200);
    CHECK(answer(b).status == 200);

    const auto sent = std::chrono::steady_clock::now();
    const int first = send_request(port, "GET /v0/capture.png");
    const int second = send_request(port, "GET /v0/capture.png");
    CHECK(answer(first).status == 504);
    CHECK(answer(second).status == 504);
    const double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - sent).count();
    // The server uses whole milliseconds of monotonic_ms(), thus the deadline can be at most 1 ms early.
    CHECK(waited >= (o.frame_timeout_ms - 1) / 1000.0);
    CHECK(server.take().empty());
    const int next = send_request(port, "GET /v0/instruments");
    queued(server, next, 1);
    for (const auto& call : server.take()) server.reply(call.ticket, 200, R"({"instruments":[]})");
    CHECK(answer(next).status == 200);
    CHECK(server.stats().timeouts == 2);
    CHECK(server.stats().busy == 1);
}

TEST_CASE("api: the frame deadline does not end a capture whose pixels the app already gave") {
    std::promise<void> encoding, release;
    auto o = frame_options();
    o.frame_timeout_ms = 1000;
    o.encode_png = [&](const uint8_t*, uint32_t, uint32_t, std::string* out) {
        encoding.set_value();
        release.get_future().wait();
        *out = "PNG held";
        return true;
    };
    caliper_api::Server server(std::move(o));
    std::string err;
    REQUIRE_MESSAGE(server.start(&err), err);
    const uint16_t port = server.port();
    const int capture = send_request(port, "GET /v0/capture.png");
    queued(server, capture, 1);
    const auto taken = server.take();
    REQUIRE(taken.size() == 1);
    server.reply_capture(taken.front().ticket, 2, 2, std::vector<uint8_t>(16, 7));
    encoding.get_future().wait();
    // The later capture expires while the encoder holds the first image.
    const Response unanswered = http(port, "GET", "/v0/capture.png", bearer());
    release.set_value();
    const Response r = answer(capture);
    CHECK(unanswered.status == 504);
    CHECK_MESSAGE(r.status == 200, r.body);
    CHECK(server.stats().timeouts == 1);
}

TEST_CASE("api: the frame deadline does not end a capture that a frame took") {
    auto o = frame_options();
    o.frame_timeout_ms = 1000;
    o.encode_png = [](const uint8_t*, uint32_t, uint32_t, std::string* out) {
        *out = "PNG late";
        return true;
    };
    caliper_api::Server server(std::move(o));
    std::string err;
    REQUIRE_MESSAGE(server.start(&err), err);
    const uint16_t port = server.port();
    // This thread takes the capture and the GPU still draws its pixels.
    const int capture = send_request(port, "GET /v0/capture.png");
    queued(server, capture, 1);
    const auto taken = server.take();
    REQUIRE(taken.size() == 1);
    // The later capture expires before the first image reaches the encoder.
    const Response unanswered = http(port, "GET", "/v0/capture.png", bearer());
    server.reply_capture(taken.front().ticket, 2, 2, std::vector<uint8_t>(16, 7));
    const Response r = answer(capture);
    CHECK(unanswered.status == 504);
    CHECK_MESSAGE(r.status == 200, r.body);
    CHECK(server.stats().timeouts == 1);
    server.stop();
}

TEST_CASE("api: stopping answers the calls still waiting with 503") {
    auto app = std::make_unique<FakeApp>();
    app->frames_on.store(false);
    const uint16_t port = app->port();
    const int a = open_socket(port);
    const std::string get = "GET /v0/capture.png?token=" + kToken + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\n\r\n";
    ::send(a, get.data(), (int)get.size(), 0);
    // Wait until the server holds the call. An answer or a close before that ends the wait.
    while (app->server->stats().pending < 1 && !sock_readable(a))
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    REQUIRE_MESSAGE(app->server->stats().pending == 1, "the call was answered or closed before the stop");
    app.reset();
    const Response r = parse_response(read_all(a));
    ::close(a);
    CHECK(r.status == 503);
    CHECK(r.body.find("closing") != std::string::npos);
}

TEST_CASE("api: capture answers 501 where the app cannot read its frame back") {
    caliper_api::Options o;
    o.capture_unavailable = "the window cannot be read back";
    FakeApp app(o);
    Response r = http(app.port(), "GET", "/v0/capture.png", bearer());
    CHECK(r.status == 501);
    CHECK(r.body == caliper_api::error_json("the window cannot be read back"));
}

TEST_CASE("api: the server refuses a token that is not a session token, and a port in use") {
    caliper_api::Options o;
    o.port = 0;
    o.token = "short";
    caliper_api::Server s(o);
    std::string err;
    CHECK_FALSE(s.start(&err));
    CHECK(err.find("session token") != std::string::npos);
    FakeApp app;
    caliper_api::Options same;
    same.port = app.port();
    same.token = kToken;
    caliper_api::Server second(same);
    CHECK_FALSE(second.start(&err));
}

// ---- the command layer's endpoints, with a gateway of the test's own ----------------------

namespace {

// A command the test lets finish: ready() once `release` is set.
struct FakePending final : caliper_api::PendingCommand {
    std::shared_ptr<std::atomic<bool>> release;
    std::optional<std::thread::id> reader;   // with a value, only this thread sees the answer
    std::string text;
    bool ready() override { return release->load() && (!reader || *reader == std::this_thread::get_id()); }
    std::string envelope() override { return text; }
    std::uint64_t completed() const override { return number; }
    std::uint64_t number = 0;
};

// Records what reaches the command layer and answers each command with its
// own fields: {"id", "ok": true, "result": {"name", "origin", "group", "args"}}.
struct FakeGateway final : caliper_api::CommandGateway {
    std::mutex mu;
    std::vector<caliper_api::CommandRequest> requests;
    std::vector<std::string> lookups;
    std::vector<std::thread::id> threads;   // where submit() and approval_json() ran
    std::shared_ptr<std::atomic<bool>> release = std::make_shared<std::atomic<bool>>(true);
    std::string envelope;   // answers each command in place of its fields
    std::optional<std::thread::id> reader;

    std::string table_json() const override { return "{\"commands\":[],\"version\":0}"; }
    std::unique_ptr<caliper_api::PendingCommand> submit(caliper_api::CommandRequest r) override {
        auto p = std::make_unique<FakePending>();
        p->release = release;
        p->reader = reader;
        Json result = Json::object(), env = Json::object();
        result.set("name", r.name);
        result.set("origin", r.origin);
        result.set("group", r.group);
        result.set("preview", r.preview);
        result.set("args", r.args);
        env.set("id", r.id);
        env.set("ok", true);
        env.set("result", result);
        p->text = envelope.empty() ? env.dump() : envelope;
        std::lock_guard<std::mutex> g(mu);
        p->number = r.name == "events.wait" ? 0 : requests.size() + 1;
        requests.push_back(std::move(r));
        threads.push_back(std::this_thread::get_id());
        return p;
    }
    std::string approval_json(const std::string& id, const std::string&) override {
        std::lock_guard<std::mutex> g(mu);
        lookups.push_back(id);
        threads.push_back(std::this_thread::get_id());
        return "{\"approval\":\"" + id + "\",\"result\":null,\"state\":\"unknown\"}";
    }
    size_t submitted() {
        std::lock_guard<std::mutex> g(mu);
        return requests.size();
    }
};

std::string json_head(size_t n, const std::string& extra = {}, const std::string& token = kToken) {
    return bearer(token) + "Content-Type: application/json\r\nContent-Length: " + std::to_string(n) + "\r\n" + extra;
}

// POST /v0/commands/<name> with a JSON body.
Response post_command(uint16_t port, const std::string& name, const std::string& body,
                      const std::string& extra = {}) {
    return http(port, "POST", "/v0/commands/" + name, json_head(body.size(), extra), {}, body);
}

// Sends a command on a socket of its own and returns the socket, to read later.
int send_command(uint16_t port, const std::string& name, const std::string& body, const std::string& extra,
                 const std::string& token = kToken) {
    const int fd = open_socket(port);
    const std::string r = "POST /v0/commands/" + name + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
                          "\r\n" + json_head(body.size(), extra, token) + "\r\n" + body;
    ::send(fd, r.data(), (int)r.size(), 0);
    return fd;
}

// Waits until `done` holds. False when `dead` holds first: the event can then no longer come.
bool wait_until(const std::function<bool()>& done, const std::function<bool()>& dead) {
    for (;;) {
        if (done()) return true;
        if (dead()) return done();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

}  // namespace

TEST_CASE("api: the launch route submits app.launch from the origin of its token and answers the result alone") {
    caliper_api::Options o;
    o.mcp_token = "api_test_mcp-token-0123456789abcd";
    FakeApp app(o);
    const uint16_t port = app.port();
    const std::string path = "/v0/instruments/ai.caliperapp.hello-world/launch";
    // An app without a command layer cannot ask the person, so it launches nothing.
    CHECK(http(port, "POST", path, bearer()).status == 404);

    auto gw = std::make_shared<FakeGateway>();
    app.server->set_command_gateway(gw);
    const caliper_test::McpConnection mcp(port, o.mcp_token);
    const Response sent = http(port, "POST", path, bearer(mcp.token()) + "X-Caliper-Group: turn-7\r\n");
    CHECK(sent.status == 200);
    const Json result = parse_json(sent.body);
    CHECK(result.find("name")->as_string() == "app.launch");
    CHECK(result.find("origin")->as_string() == "mcp");
    CHECK(result.find("group")->as_string() == "turn-7");
    CHECK(result.find("args")->as_string() == "{\"id\":\"ai.caliperapp.hello-world\"}");
    REQUIRE(gw->submitted() == 1);
    CHECK_FALSE(gw->requests[0].connection.empty());   // only this client reads the approval's answer
    CHECK(http(port, "POST", path, bearer()).status == 200);
    REQUIRE(gw->submitted() == 2);
    CHECK(gw->requests[1].origin == "api");

    // A refusal keeps its code, and a held launch its approval ID.
    gw->envelope = "{\"id\":\"api-3\",\"ok\":false,\"error\":{\"code\":\"command.needs_approval\",\"message\":\"Waits.\","
                   "\"where\":\"\",\"approval\":\"ap-1\"}}";
    const Response held = http(port, "POST", path, bearer());
    CHECK(held.status == 409);
    CHECK(parse_json(held.body).find("error")->as_string() == "Waits.");
    CHECK(parse_json(held.body).find("code")->as_string() == "command.needs_approval");
    CHECK(parse_json(held.body).find("approval")->as_string() == "ap-1");
    gw->envelope = "{\"id\":\"api-4\",\"ok\":false,\"error\":{\"code\":\"app.instrument_not_found\",\"message\":\"None.\","
                   "\"where\":\"args.id\"}}";
    const Response none = http(port, "POST", path, bearer());
    CHECK(none.status == 404);
    CHECK_FALSE(parse_json(none.body).has("approval"));

    // Refused requests never reach the command layer.
    const size_t before = gw->submitted();
    CHECK(http(port, "POST", path + "?token=" + kToken).status == 401);
    CHECK(http(port, "POST", path, bearer() + "Content-Length: 2\r\n").status == 413);
    CHECK(http(port, "POST", "/v0/instruments/a%2Fb/launch", bearer()).status == 400);
    CHECK(gw->submitted() == before);
}

TEST_CASE("api: the command layer's routes and the methods they take") {
    const auto table = caliper_api::route("GET", "/v0/commands");
    CHECK(table.route == Route::Commands);
    CHECK(table.method_ok);
    const auto cmd = caliper_api::route("POST", "/v0/commands/blueprint.new");
    CHECK(cmd.route == Route::Command);
    CHECK(cmd.method_ok);
    CHECK(cmd.name == "blueprint.new");
    CHECK_FALSE(caliper_api::route("GET", "/v0/commands/blueprint.new").method_ok);
    CHECK(std::string(caliper_api::route("GET", "/v0/commands/blueprint.new").allow) == "POST");
    CHECK_FALSE(caliper_api::route("POST", "/v0/commands").method_ok);
    const auto ap = caliper_api::route("GET", "/v0/approvals/ap-3");
    CHECK(ap.route == Route::Approval);
    CHECK(ap.method_ok);
    CHECK(ap.name == "ap-3");
    CHECK_FALSE(caliper_api::route("POST", "/v0/approvals/ap-3").method_ok);
    // An unknown name is routed: the command layer answers command.unknown.
    CHECK(caliper_api::route("POST", "/v0/commands/no.such").route == Route::Command);
    for (const std::string none : {std::string("/v0/commands/"), std::string("/v0/commands/a/b"),
                                   std::string("/v0/commands/x/"), "/v0/commands/" + std::string(129, 'a'),
                                   std::string("/v0/approvals/"), std::string("/v0/approvals/a/b"),
                                   std::string("/v0/approvals"), std::string("/v0/command/x")}) {
        CAPTURE(none);
        CHECK(caliper_api::route("POST", none).route == Route::None);
        CHECK(caliper_api::route("GET", none).route == Route::None);
    }
    CHECK(caliper_api::plausible_approval_id("ap-12"));
    CHECK(caliper_api::plausible_approval_id("a.b_c:d-1"));
    CHECK_FALSE(caliper_api::plausible_approval_id(""));
    CHECK_FALSE(caliper_api::plausible_approval_id(std::string(129, 'a')));
    CHECK_FALSE(caliper_api::plausible_approval_id("ap%2D1"));
}

TEST_CASE("api: a command request is checked for its headers and its body's length and type, in order") {
    using caliper_api::check;
    const auto auth = std::make_pair(std::string("authorization"), "Bearer " + kToken);
    const auto json = std::make_pair(std::string("content-type"), std::string("application/json"));
    const auto len = std::make_pair(std::string("content-length"), std::string("2"));
    const std::string path = "/v0/commands/blueprint.get";
    // Without a command layer the three endpoints are 404, before the token.
    CHECK(check(req("POST", path, {auth, json, len}), kToken).status == 404);
    CHECK(check(req("GET", "/v0/commands", {auth}), kToken).status == 404);
    CHECK(check(req("GET", "/v0/approvals/ap-1", {auth}), kToken).status == 404);
    CHECK(check(req("GET", "/v0/commands"), kToken, true).status == 401);
    CHECK(check(req("GET", "/v0/commands", {auth}), kToken, true).status == 0);
    CHECK(check(req("GET", "/v0/commands", {auth, {"content-length", "3"}}), kToken, true).status == 413);
    CHECK(check(req("GET", "/v0/approvals/ap-1", {auth}), kToken, true).status == 0);
    CHECK(check(req("GET", "/v0/approvals/a%2Fb", {auth}), kToken, true).status == 400);

    const caliper_api::Verdict ok = check(req("POST", path, {auth, json, len}), kToken, true);
    CHECK(ok.status == 0);
    CHECK(ok.origin == "api");
    CHECK(ok.routed.name == "blueprint.get");
    CHECK(check(req("POST", path, {{"origin", "https://evil.example"}, auth, json, len}), kToken, true).status == 403);
    CHECK(check(req("GET", path, {auth, json, len}), kToken, true).status == 405);
    CHECK(check(req("POST", path, {json, len}), kToken, true).status == 401);
    CHECK(check(req("POST", path + "?token=" + kToken, {json, len}), kToken, true).status == 401);
    CHECK(check(req("POST", path, {auth, json, len, len}), kToken, true).status == 400);
    CHECK(check(req("POST", path, {auth, json, json, len}), kToken, true).status == 400);
    // X-Caliper-Origin is ignored, repeated or not: the origin is the token's.
    CHECK(check(req("POST", path, {auth, json, len, {"x-caliper-origin", "mcp"}, {"x-caliper-origin", "mcp"}}),
                kToken, true).status == 0);
    CHECK(check(req("POST", path, {auth, json, len, {"x-caliper-preview", "a"}, {"x-caliper-preview", "b"}}), kToken,
                true).status == 400);
    CHECK(check(req("POST", path, {auth, json, len, {"x-caliper-preview", "a"}}), kToken, true).status == 0);
    CHECK(check(req("POST", path, {auth, json, len, {"transfer-encoding", "chunked"}}), kToken, true).status == 501);
    CHECK(check(req("POST", path, {auth, json}), kToken, true).status == 411);
    CHECK(check(req("POST", path, {auth, json, {"content-length", "1e3"}}), kToken, true).status == 400);
    CHECK(check(req("POST", path, {auth, json, {"content-length", "1048577"}}), kToken, true).status == 413);
    CHECK(check(req("POST", path, {auth, json, {"content-length", "1048576"}}), kToken, true).status == 0);
    CHECK(check(req("POST", path, {auth, json, {"content-length", std::string(30, '9')}}), kToken, true).status == 413);
    CHECK(check(req("POST", path, {auth, len}), kToken, true).status == 415);
    CHECK(check(req("POST", path, {auth, len, {"content-type", "text/plain"}}), kToken, true).status == 415);
    CHECK(check(req("POST", path, {auth, len, {"content-type", "Application/JSON; charset=utf-8"}}), kToken, true)
              .status == 0);
    // The origin is the token's, whatever X-Caliper-Origin claims: the
    // session token runs as api, the API file's as mcp, an agent's as agent.
    const std::string mcp = "api_mcp_token-0123456789abcdefghij";
    const std::string agent = "api_agent_token-0123456789abcdefgh";
    caliper_api::TokenTable tokens;
    tokens.entries = {{kToken, "api"}, {mcp, "mcp"}, {agent, "agent"}};
    for (const char* claim : {"", "api", "mcp", "agent", "ui", "builder", "viewer", "MCP", "mcp, agent"}) {
        CAPTURE(claim);
        for (const auto& entry : tokens.entries) {
            CAPTURE(entry.origin);
            std::vector<std::pair<std::string, std::string>> h = {{"authorization", "Bearer " + entry.token}, json, len};
            if (*claim) h.push_back({"x-caliper-origin", claim});
            const caliper_api::Verdict v = check(req("POST", path, h), tokens, true);
            CHECK(v.status == 0);
            CHECK(v.origin == entry.origin);
        }
    }
    // A token the table does not hold is 401.
    CHECK(check(req("POST", path, {{"authorization", "Bearer api_other_token-0123456789abcdefg"}, json, len}), tokens,
                true).status == 401);
}

TEST_CASE("api: the viewer token passes only the blueprint page and the page's reads, from the viewer origin") {
    using caliper_api::check;
    const std::string vt = "api_viewer_token-0123456789abcdefgh";
    const auto as_viewer = std::make_pair(std::string("authorization"), "Bearer " + vt);
    const auto json = std::make_pair(std::string("content-type"), std::string("application/json"));
    const auto len = std::make_pair(std::string("content-length"), std::string("2"));
    CHECK(caliper_api::route("GET", "/v0/blueprint").route == Route::BlueprintPage);
    CHECK_FALSE(caliper_api::route("POST", "/v0/blueprint").method_ok);
    CHECK(caliper_api::route("GET", "/v0/blueprint/").route == Route::None);
    // The WebAssembly views' three files beside the page, by those names only.
    for (const char* name : caliper_api::kBlueprintAssets) {
        CAPTURE(name);
        const caliper_api::Routed a = caliper_api::route("GET", std::string("/v0/blueprint/") + name);
        CHECK(a.route == Route::BlueprintAsset);
        CHECK(a.name == name);
        CHECK(a.method_ok);
        CHECK(check(req("GET", std::string("/v0/blueprint/") + name + "?token=" + vt), kToken, true, vt).status == 0);
        CHECK(check(req("GET", std::string("/v0/blueprint/") + name + "?token=" + vt), kToken, true, vt).viewer);
        CHECK(check(req("GET", std::string("/v0/blueprint/") + name), kToken, true, vt).status == 401);
        CHECK_FALSE(caliper_api::route("POST", std::string("/v0/blueprint/") + name).method_ok);
    }
    for (const char* bad : {"/v0/blueprint/../api.json", "/v0/blueprint/caliper-views.js/x", "/v0/blueprint/blueprint.html", "/v0/blueprint/api.json",
                            "/v0/blueprint/caliper-views.wasm.map", "/v0/blueprint//caliper-views.js", "/v0/blueprint/%2e%2e%2fapi.json"}) {
        CAPTURE(bad);
        CHECK(caliper_api::route("GET", bad).route == Route::None);
    }
    CHECK(caliper_api::viewer_command("panel.data"));
    CHECK(caliper_api::viewer_command("blueprint.get"));
    CHECK(caliper_api::viewer_command("instrument.list"));
    CHECK_FALSE(caliper_api::viewer_command("panel.remove"));
    CHECK_FALSE(caliper_api::viewer_command("data.query"));
    // The refusal names each command that the token can send.
    const std::string refusal = check(req("GET", "/v0/commands?token=" + vt), kToken, true, vt).message;
    for (const char* name : caliper_api::kViewerCommands) CHECK(refusal.find(name) != std::string::npos);

    // The page, with either token in its address; without a viewer token the
    // viewer's is just a wrong token.
    CHECK(check(req("GET", "/v0/blueprint?token=" + vt), kToken, true, vt).status == 0);
    CHECK(check(req("GET", "/v0/blueprint?token=" + vt), kToken, true, vt).viewer);
    CHECK(check(req("GET", "/v0/blueprint?token=" + kToken), kToken, true, vt).status == 0);
    CHECK_FALSE(check(req("GET", "/v0/blueprint?token=" + kToken), kToken, true, vt).viewer);
    CHECK(check(req("GET", "/v0/blueprint?token=" + vt), kToken, true).status == 401);
    CHECK(check(req("GET", "/v0/blueprint"), kToken, true, vt).status == 401);

    // Its commands come from the viewer origin; the rest is 403.
    const caliper_api::Verdict v = check(req("POST", "/v0/commands/panel.data", {as_viewer, json, len}), kToken, true, vt);
    CHECK(v.status == 0);
    CHECK(v.origin == "viewer");
    CHECK(check(req("POST", "/v0/commands/panel.data", {as_viewer, json, len, {"x-caliper-origin", "viewer"}}), kToken,
                true, vt).status == 0);
    CHECK(check(req("POST", "/v0/commands/panel.data", {as_viewer, json, len, {"x-caliper-origin", "mcp"}}), kToken,
                true, vt).status == 400);
    CHECK(check(req("POST", "/v0/commands/panel.data?token=" + vt, {json, len}), kToken, true, vt).status == 401);
    for (const char* path : {"/v0/commands/panel.remove", "/v0/commands/data.query", "/v0/instruments/x/launch"}) {
        CAPTURE(path);
        CHECK(check(req("POST", path, {as_viewer, json, len}), kToken, true, vt).status == 403);
    }
    for (const char* path : {"/v0/info", "/v0/instruments", "/v0/commands", "/v0/approvals/ap-1"}) {
        CAPTURE(path);
        CHECK(check(req("GET", path, {as_viewer}), kToken, true, vt).status == 403);
    }
    for (const auto& request : {req("GET", "/v0/capture.png", {as_viewer}),
                                req("POST", "/v0/commands/capture.frame", {as_viewer, json, len})}) {
        const auto capture = check(request, kToken, true, vt);
        CHECK(capture.status == 0);
        CHECK(capture.origin == "viewer");
    }
    // The session token's commands run as api, a claim of viewer included.
    const auto auth = std::make_pair(std::string("authorization"), "Bearer " + kToken);
    const caliper_api::Verdict claimed =
        check(req("POST", "/v0/commands/panel.remove", {auth, json, len, {"x-caliper-origin", "viewer"}}), kToken, true, vt);
    CHECK(claimed.status == 0);
    CHECK(claimed.origin == "api");
    CHECK_FALSE(claimed.viewer);

    // The server refuses a viewer token that is not a token, or is the session token.
    for (const std::string bad : {std::string("short"), kToken}) {
        caliper_api::Options o;
        o.port = 0;
        o.token = kToken;
        o.viewer_token = bad;
        caliper_api::Server server(o);
        std::string err;
        CHECK_FALSE(server.start(&err));
        CHECK(err.find("viewer token") != std::string::npos);
    }
}

// ---- the browser session (api_server.h, THE BROWSER SESSION) -------------------------------

namespace {

const std::string kLaunch = "api_launch_code-0123456789abcdefgh";    // the link's launch code
const std::string kSession = "api_session_token-0123456789abcdef";   // the browser access token
const std::string kAsset = "api_asset_token-0123456789abcdefghi";     // its asset token

// The commands of the app's own instrument page, Runs panel, project tabs and
// review cards, which the browser session runs as the person does in the app.
const std::vector<std::string> kPersonUiCommands = {
    "app.detach", "app.open_tab", "app.decide_save",
    "cursor.get", "cursor.set", "cursor.step", "run.state", "run.pause", "run.set_param", "run.action",
    "state.get", "state.set", "control.set", "selection.get", "selection.set", "blueprint.get", "panel.data",
    "run.eval", "run.list", "run.start", "run.fork", "run.stop", "instrument.list", "instrument.open",
    "approval.decide", "approval.cancel", "approval.result", "events.wait", "job.cancel"};

const std::string kUsed = "api_used_launch_code-0123456789abcd";  // the code the live session came from

caliper_api::TokenTable browser_tokens(uint16_t port = 7341) {
    caliper_api::TokenTable t;
    t.entries = {{kToken, "api"}, {kLaunch, "launch"}, {kSession, "ui", "browser"}, {kAsset, "asset"}, {kUsed, "used"}};
    t.port = port;
    return t;
}

// The page's exchange: POST /v0/session with the launch code.
struct Exchanged {
    int status = 0;
    std::string token, asset_token, origin;
};
Exchanged exchange_code(uint16_t port, const std::string& code, const std::string& extra = {}, const std::string& host = {}) {
    const Response r = http(port, "POST", "/v0/session", "Authorization: Bearer " + code + "\r\nContent-Length: 0\r\n" + extra, host);
    Exchanged e;
    e.status = r.status;
    if (r.status != 200) return e;
    const Json j = parse_json(r.body);
    e.token = j.find("token")->as_string();
    e.asset_token = j.find("asset_token")->as_string();
    e.origin = j.find("origin")->as_string();
    return e;
}

// The page itself with the session token in the Authorization header: 200
// while the session lives, 401 once it ended.
int page_with(uint16_t port, const std::string& token) {
    return http(port, "GET", "/v0/blueprint", "Authorization: Bearer " + token + "\r\n").status;
}

caliper_api::Options page_options() {
    caliper_api::Options o;
    o.blueprint_page_html = "<html>page</html>";
    return o;
}

}  // namespace

TEST_CASE("api: the launch code opens only the page and its exchange") {
    using caliper_api::check;
    const caliper_api::TokenTable t = browser_tokens();
    CHECK(caliper_api::route("POST", "/v0/session").route == Route::Session);
    CHECK(caliper_api::route("DELETE", "/v0/session").method_ok);
    CHECK_FALSE(caliper_api::route("GET", "/v0/session").method_ok);
    CHECK(std::string(caliper_api::route("GET", "/v0/session").allow) == "POST, DELETE");
    CHECK(check(req("GET", "/v0/blueprint?token=" + kLaunch), t).status == 0);
    const caliper_api::Verdict ex = check(req("POST", "/v0/session", {{"authorization", "Bearer " + kLaunch}}), t);
    CHECK(ex.status == 0);
    CHECK(ex.session_credential == kLaunch);
    // A POST takes it in the header only, as every POST does.
    CHECK(check(req("POST", "/v0/session?token=" + kLaunch), t).status == 401);
    const auto as_code = std::make_pair(std::string("authorization"), "Bearer " + kLaunch);
    CHECK(check(req("DELETE", "/v0/session", {as_code}), t).status == 403);
    CHECK(check(req("POST", "/v0/commands/panel.data", {as_code, {"content-type", "application/json"},
                                                        {"content-length", "2"}}), t, true).status == 403);
    for (const char* path : {"/v0/info", "/v0/instruments", "/v0/approvals/ap-1", "/v0/blueprint/caliper-views.js"}) {
        CAPTURE(path);
        CHECK(check(req("GET", std::string(path) + "?token=" + kLaunch), t, true).status == 403);
    }
    // The used code reaches only the exchange, which revokes its session.
    const caliper_api::Verdict reuse = check(req("POST", "/v0/session", {{"authorization", "Bearer " + kUsed}}), t);
    CHECK(reuse.status == 0);
    CHECK(reuse.session_credential == kUsed);
    CHECK(check(req("GET", "/v0/blueprint?token=" + kUsed), t).status == 401);
    CHECK(check(req("DELETE", "/v0/session", {{"authorization", "Bearer " + kUsed}}), t).status == 401);
    CHECK(check(req("POST", "/v0/commands/panel.data", {{"authorization", "Bearer " + kUsed},
                                                        {"content-type", "application/json"}, {"content-length", "2"}}),
                t, true).status == 401);
    // /v0/session takes no other token, but tells the read-only link's page
    // that its viewer token reads as the viewer (on_request answers it).
    for (const std::string& other : {kToken, kAsset}) {
        CAPTURE(other);
        CHECK(check(req("POST", "/v0/session", {{"authorization", "Bearer " + other}}), t).status == 403);
    }
    caliper_api::TokenTable with_viewer = t;
    with_viewer.entries.push_back({"api_viewer_token-0123456789abcdefgh", "viewer"});
    const caliper_api::Verdict asks =
        check(req("POST", "/v0/session", {{"authorization", "Bearer api_viewer_token-0123456789abcdefgh"}}), with_viewer);
    CHECK(asks.status == 0);
    CHECK(asks.viewer);
    CHECK(check(req("DELETE", "/v0/session", {{"authorization", "Bearer api_viewer_token-0123456789abcdefgh"}}),
                with_viewer).status == 403);
}

TEST_CASE("api: the browser access token runs only the commands of the person's own instrument page, Runs panel, tabs and cards") {
    using caliper_api::check;
    const caliper_api::TokenTable t = browser_tokens();
    const auto as_session = std::make_pair(std::string("authorization"), "Bearer " + kSession);
    const auto json = std::make_pair(std::string("content-type"), std::string("application/json"));
    const auto len = std::make_pair(std::string("content-length"), std::string("2"));
    for (const std::string& name : kPersonUiCommands) {
        CAPTURE(name);
        const caliper_api::Verdict v = check(req("POST", "/v0/commands/" + name, {as_session, json, len}), t, true);
        CHECK(v.status == 0);
        CHECK(v.origin == "ui");
        CHECK(v.client == "browser");
    }
    // Builder and agent commands, file and workspace writes, and what only a
    // piece or an agent sends.
    for (const char* name : {"blueprint.set_text", "blueprint.new", "panel.create", "layout.lock", "camera.save",
                             "instrument.save", "instrument.remove", "loader.run", "data.import", "data.query",
                             "catalog.sample", "piece.save", "history.undo", "history.list", "intervene.set",
                             "trace.run", "patch.sweep", "app.launch", "app.stop_instrument",
                             "review.status", "camera.set", "provenance.approve"}) {
        CAPTURE(name);
        CHECK(check(req("POST", std::string("/v0/commands/") + name, {as_session, json, len}), t, true).status == 403);
    }
    for (const auto& request : {req("GET", "/v0/capture.png", {as_session}),
                                req("POST", "/v0/commands/capture.frame", {as_session, json, len})}) {
        const auto capture = check(request, t, true);
        CHECK(capture.status == 0);
        CHECK(capture.origin == "ui");
    }
    // It reads a card's outcome and the page, and ends its session.
    CHECK(check(req("GET", "/v0/approvals/ap-1", {as_session}), t, true).status == 0);
    CHECK(check(req("GET", "/v0/blueprint", {as_session}), t, true).status == 0);
    const caliper_api::Verdict end = check(req("DELETE", "/v0/session", {as_session}), t, true);
    CHECK(end.status == 0);
    CHECK(end.session_credential == kSession);
    CHECK(check(req("POST", "/v0/session", {as_session}), t, true).status == 403);
    for (const char* path : {"/v0/info", "/v0/instruments", "/v0/commands", "/v0/blueprint/caliper-views.js"}) {
        CAPTURE(path);
        CHECK(check(req("GET", path, {as_session}), t, true).status == 403);
    }
    CHECK(check(req("POST", "/v0/instruments/x/launch", {as_session}), t, true).status == 403);
    // It never travels in an address.
    for (const char* path : {"/v0/blueprint", "/v0/approvals/ap-1", "/v0/blueprint/caliper-views.js"}) {
        CAPTURE(path);
        CHECK(check(req("GET", std::string(path) + "?token=" + kSession), t, true).status == 401);
    }
    // The asset token opens the views' files only, in their addresses.
    for (const char* name : caliper_api::kBlueprintAssets) {
        CAPTURE(name);
        CHECK(check(req("GET", std::string("/v0/blueprint/") + name + "?token=" + kAsset), t, true).status == 0);
    }
    CHECK(check(req("GET", "/v0/blueprint?token=" + kAsset), t, true).status == 403);
    CHECK(check(req("POST", "/v0/commands/panel.data", {{"authorization", "Bearer " + kAsset}, json, len}), t, true).status == 403);
}

TEST_CASE("api: only a browser session can send the context of a control") {
    using caliper_api::check;
    const caliper_api::TokenTable t = browser_tokens();
    const auto as_session = std::make_pair(std::string("authorization"), "Bearer " + kSession);
    const auto as_api = std::make_pair(std::string("authorization"), "Bearer " + kToken);
    const auto json = std::make_pair(std::string("content-type"), std::string("application/json"));
    const auto len = std::make_pair(std::string("content-length"), std::string("2"));
    const std::pair<std::string, std::string> panel{"x-caliper-source-panel", "lr%20slider"};
    const std::pair<std::string, std::string> drag{"x-caliper-parameter-drag", "1"};
    const std::pair<std::string, std::string> attachment{"x-caliper-control-attachment", "train.py%2F17%2F42%2F1%2F2"};

    const caliper_api::Verdict v =
        check(req("POST", "/v0/commands/run.set_param", {as_session, json, len, panel, drag, attachment}), t, true);
    CHECK(v.status == 0);
    CHECK(v.source_panel == "lr slider");
    CHECK(v.parameter_drag);
    CHECK(v.control_attachment == std::optional<std::string>("train.py/17/42/1/2"));
    // The release of a drag has no drag header, and a command with no context has none.
    const caliper_api::Verdict release = check(req("POST", "/v0/commands/run.set_param", {as_session, json, len, panel}), t, true);
    CHECK(release.status == 0);
    CHECK_FALSE(release.parameter_drag);
    CHECK_FALSE(release.control_attachment);

    // A drag value has no journal entry until its release, thus no other
    // token gets the context: it learns that with 400.
    for (const auto& h : {panel, drag, attachment}) {
        CAPTURE(h.first);
        const caliper_api::Verdict other = check(req("POST", "/v0/commands/run.set_param", {as_api, json, len, h}), t, true);
        CHECK(other.status == 400);
        CHECK(other.message.find("requires a browser access token") != std::string::npos);
        CHECK(check(req("POST", "/v0/commands/run.set_param", {as_session, json, len, h, h}), t, true).status == 400);
    }
    CHECK(check(req("POST", "/v0/commands/run.set_param", {as_session, json, len, {"x-caliper-parameter-drag", "yes"}}), t, true)
              .status == 400);
    CHECK(check(req("POST", "/v0/commands/run.set_param", {as_session, json, len, {"x-caliper-source-panel", "lr%zz"}}), t, true)
              .status == 400);
}

TEST_CASE("api: the browser session's tokens are refused with the Origin of any page but the server's own") {
    using caliper_api::check;
    const caliper_api::TokenTable t = browser_tokens(7341);
    const auto as_session = std::make_pair(std::string("authorization"), "Bearer " + kSession);
    const auto as_code = std::make_pair(std::string("authorization"), "Bearer " + kLaunch);
    for (const char* own : {"http://127.0.0.1:7341", "http://localhost:7341"}) {
        CAPTURE(own);
        CHECK(check(req("POST", "/v0/session", {as_code, {"origin", own}}), t).status == 0);
        CHECK(check(req("GET", "/v0/approvals/ap-1", {as_session, {"origin", own}}), t, true).status == 0);
    }
    for (const char* other : {"http://127.0.0.1:8888", "http://localhost:8888", "http://127.0.0.1", "https://127.0.0.1:7341", "null"}) {
        CAPTURE(other);
        CHECK(check(req("POST", "/v0/session", {as_code, {"origin", other}}), t).status == 403);
        CHECK(check(req("GET", "/v0/approvals/ap-1", {as_session, {"origin", other}}), t, true).status == 403);
        CHECK(check(req("GET", "/v0/blueprint/caliper-views.js?token=" + kAsset, {{"origin", other}}), t).status == 403);
    }
    CHECK(check(req("POST", "/v0/session", {as_code, {"origin", "https://evil.example"}}), t).status == 403);
    // Without the server's port no Origin header passes with them.
    CHECK(check(req("POST", "/v0/session", {as_code, {"origin", "http://127.0.0.1:7341"}}), browser_tokens(0)).status == 403);
}

TEST_CASE("api: the page exchanges its launch code once, and a second exchange ends the session it opened") {
    FakeApp app(page_options());
    const uint16_t port = app.port();
    const std::string code = app.server->issue_launch_code();
    CHECK(code.size() == 32);   // caliper_net::random_token(): 24 random bytes in base64url
    CHECK_FALSE(app.server->session_open());
    // The page loads with the code in its address, which does not use it up.
    CHECK(http(port, "GET", "/v0/blueprint?token=" + code).status == 200);
    CHECK(http(port, "GET", "/v0/blueprint?token=" + code).status == 200);
    const Exchanged first = exchange_code(port, code, "Origin: http://127.0.0.1:" + std::to_string(port) + "\r\n");
    REQUIRE(first.status == 200);
    CHECK(first.origin == "ui");
    CHECK(first.token.size() == 32);
    CHECK(first.asset_token.size() == 32);
    CHECK(first.token != first.asset_token);
    CHECK(app.server->session_open());
    CHECK(page_with(port, first.token) == 200);
    // A read of the page with the used code is refused, and it leaves the session alone.
    CHECK(http(port, "GET", "/v0/blueprint?token=" + code).status == 401);
    CHECK(page_with(port, first.token) == 200);
    // A second exchange is refused, and it ends the session that the code
    // opened (RFC 6749, section 4.1.2), whoever made the first.
    CHECK(exchange_code(port, code).status == 401);
    CHECK_FALSE(app.server->session_open());
    CHECK(page_with(port, first.token) == 401);
    CHECK(http(port, "GET", "/v0/blueprint/caliper-views.js?token=" + first.asset_token).status == 401);
    // Once it ended, the code is only a wrong token.
    CHECK(exchange_code(port, code).status == 401);
}

// After a reload, the address of a browser session's page holds no token. The page itself says then how to open it again.
TEST_CASE("api: a refused request for the page gets the page with the status 401 and no data") {
    FakeApp app(page_options());
    const uint16_t port = app.port();
    const std::string code = app.server->issue_launch_code();
    const Exchanged session = exchange_code(port, code);
    REQUIRE(session.status == 200);
    const std::string page = "/v0/blueprint";
    for (const std::string& target : {page, page + "?instrument=dash", page + "?token=" + code, page + "?token=nope"}) {
        CAPTURE(target);
        const Response r = http(port, "GET", target);
        CHECK(r.status == 401);
        CHECK(r.headers.at("content-type") == "text/html; charset=utf-8");
        CHECK(r.headers.at("content-security-policy").find("default-src 'none'") != std::string::npos);
        CHECK(r.headers.at("referrer-policy") == "no-referrer");
        CHECK(r.headers.at("www-authenticate").rfind("Bearer", 0) == 0);
        CHECK(r.body == page_options().blueprint_page_html);   // the file of the build, for each request
    }
    CHECK(app.server->session_open());
    // The other routes, and a build without the page, keep the JSON error.
    CHECK(http(port, "GET", "/v0/info").headers.at("content-type") == "application/json");
    CHECK(http(port, "GET", page + "/" + caliper_api::kBlueprintAssets[0]).headers.at("content-type") == "application/json");
    FakeApp without;
    const Response none = http(without.port(), "GET", page);
    CHECK(none.status == 401);
    CHECK(none.headers.at("content-type") == "application/json");
}

TEST_CASE("api: an exchange with a wrong Host or another page's Origin is refused and leaves the code unused") {
    FakeApp app(page_options());
    const uint16_t port = app.port();
    const std::string code = app.server->issue_launch_code();
    CHECK(exchange_code(port, code, {}, "evil.example:" + std::to_string(port)).status == 403);
    CHECK(exchange_code(port, code, {}, "127.0.0.1:1").status == 403);
    CHECK(exchange_code(port, code, "Origin: https://evil.example\r\n").status == 403);
    CHECK(exchange_code(port, code, "Origin: http://127.0.0.1:8888\r\n").status == 403);
    CHECK(http(port, "GET", "/v0/blueprint?token=" + code, {}, "evil.example:" + std::to_string(port)).status == 403);
    CHECK_FALSE(app.server->session_open());
    CHECK(exchange_code(port, code, "Origin: http://localhost:" + std::to_string(port) + "\r\n").status == 200);
}

TEST_CASE("api: the read-only link's page learns at /v0/session that its viewer token reads as the viewer") {
    caliper_api::Options o = page_options();
    o.viewer_token = "api_viewer_token-0123456789abcdefgh";
    FakeApp app(o);
    const Response r = http(app.port(), "POST", "/v0/session",
                            "Authorization: Bearer " + o.viewer_token + "\r\nContent-Length: 0\r\n");
    CHECK(r.status == 200);
    CHECK(r.body == "{\"origin\":\"viewer\"}");
    CHECK_FALSE(app.server->session_open());
    CHECK(http(app.port(), "DELETE", "/v0/session", "Authorization: Bearer " + o.viewer_token + "\r\n").status == 403);
}

TEST_CASE("api: an expired launch code is refused") {
    std::atomic<uint64_t> clock{1000};
    caliper_api::Options o = page_options();
    o.now_ms = [&clock] { return clock.load(); };
    FakeApp app(o);
    const uint16_t port = app.port();
    const std::string code = app.server->issue_launch_code();
    clock.store(1000 + (uint64_t)o.launch_code_life_ms);
    CHECK(http(port, "GET", "/v0/blueprint?token=" + code).status == 401);
    CHECK(exchange_code(port, code).status == 401);
    CHECK_FALSE(app.server->session_open());
    // A code one millisecond inside its life is exchanged.
    const std::string fresh = app.server->issue_launch_code();
    clock.store(clock.load() + (uint64_t)o.launch_code_life_ms - 1);
    CHECK(exchange_code(port, fresh).status == 200);
}

TEST_CASE("api: a second exchange after the code's life is refused and leaves the session alive") {
    std::atomic<uint64_t> clock{1000};
    caliper_api::Options o = page_options();
    o.now_ms = [&clock] { return clock.load(); };
    FakeApp app(o);
    const uint16_t port = app.port();
    const std::string code = app.server->issue_launch_code();
    const Exchanged s = exchange_code(port, code);
    REQUIRE(s.status == 200);
    // A history's link or a preload after the code's life: refused, and the session goes on.
    clock.store(1000 + (uint64_t)o.launch_code_life_ms);
    CHECK(exchange_code(port, code).status == 401);
    CHECK(app.server->session_open());
    CHECK(page_with(port, s.token) == 200);
}

TEST_CASE("api: the browser session ends at once when the page comes back to the app") {
    FakeApp app(page_options());
    auto gw = std::make_shared<FakeGateway>();
    app.server->set_command_gateway(gw);
    const uint16_t port = app.port();
    const std::string code = app.server->issue_launch_code();
    const Exchanged s = exchange_code(port, code);
    REQUIRE(s.status == 200);
    app.server->end_session("the page came back to the app");
    CHECK_FALSE(app.server->session_open());
    CHECK(page_with(port, s.token) == 401);
    CHECK(http(port, "GET", "/v0/approvals/ap-1", "Authorization: Bearer " + s.token + "\r\n").status == 401);
    CHECK(http(port, "DELETE", "/v0/session", "Authorization: Bearer " + s.token + "\r\n").status == 401);
    CHECK(http(port, "GET", "/v0/blueprint/caliper-views.js?token=" + s.asset_token).status == 401);
    CHECK(gw->lookups.empty());
    // An unused code ends with it.
    const std::string unused = app.server->issue_launch_code();
    app.server->end_session("the page came back to the app");
    CHECK(exchange_code(port, unused).status == 401);
    app.server->set_command_gateway(nullptr);
}

TEST_CASE("api: the page's DELETE /v0/session ends the browser session as the page closes") {
    FakeApp app(page_options());
    const uint16_t port = app.port();
    const Exchanged s = exchange_code(port, app.server->issue_launch_code());
    REQUIRE(s.status == 200);
    const Response bye = http(port, "DELETE", "/v0/session", "Authorization: Bearer " + s.token + "\r\n");
    CHECK(bye.status == 200);
    CHECK_FALSE(app.server->session_open());
    CHECK(page_with(port, s.token) == 401);
}

TEST_CASE("api: a new browser link replaces the session it finds, whose tokens are then refused") {
    FakeApp app(page_options());
    const uint16_t port = app.port();
    const std::string first_code = app.server->issue_launch_code();
    const Exchanged first = exchange_code(port, first_code);
    REQUIRE(first.status == 200);
    const std::string second_code = app.server->issue_launch_code();
    CHECK_FALSE(app.server->session_open());
    CHECK(page_with(port, first.token) == 401);
    const Exchanged second = exchange_code(port, second_code);
    REQUIRE(second.status == 200);
    CHECK(page_with(port, second.token) == 200);
    CHECK(page_with(port, first.token) == 401);
    // A link replaced before its page opened is dead too.
    const std::string unused = app.server->issue_launch_code();
    const std::string newest = app.server->issue_launch_code();
    CHECK(exchange_code(port, unused).status == 401);
    CHECK(exchange_code(port, newest).status == 200);
}

TEST_CASE("api: the browser session ends when the server stops, as the app quits") {
    caliper_api::Options o = page_options();
    o.port = 0;
    o.token = kToken;
    caliper_api::Server server(o);
    std::string err;
    REQUIRE_MESSAGE(server.start(&err), err);
    const Exchanged s = exchange_code(server.port(), server.issue_launch_code());
    REQUIRE(s.status == 200);
    server.stop();
    CHECK_FALSE(server.session_open());
    REQUIRE_MESSAGE(server.start(&err), err);
    CHECK(page_with(server.port(), s.token) == 401);
    server.stop();
}

TEST_CASE("api: a command of a browser session that ended while it waited for the frame thread never runs") {
    FakeApp app(page_options());
    auto gw = std::make_shared<FakeGateway>();
    app.server->set_command_gateway(gw);
    const uint16_t port = app.port();
    const Exchanged s = exchange_code(port, app.server->issue_launch_code());
    REQUIRE(s.status == 200);
    app.frames_on.store(false);
    const std::string body = "{}";
    const int fd = open_socket(port);
    const std::string r = "POST /v0/commands/run.pause HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
                          "\r\nAuthorization: Bearer " + s.token + "\r\nContent-Type: application/json\r\nContent-Length: " +
                          std::to_string(body.size()) + "\r\n\r\n" + body;
    ::send(fd, r.data(), (int)r.size(), 0);
    REQUIRE_MESSAGE(wait_until([&] { return app.server->stats().pending == 1; }, [&] { return sock_readable(fd); }),
                    "the call was answered or closed before the server held it");
    app.server->end_session("the page came back to the app");
    app.frames_on.store(true);
    const Response late = parse_response(read_all(fd));
    ::close(fd);
    CHECK(late.status == 401);
    CHECK(gw->submitted() == 0);
    app.server->set_command_gateway(nullptr);
}

TEST_CASE("api: the stream refuses the browser session's tokens") {
    FakeApp app(page_options());
    const Exchanged s = exchange_code(app.port(), app.server->issue_launch_code());
    REQUIRE(s.status == 200);
    const auto refused = [&](const std::string& t) {
        std::string role, why;
        const bool opened = viewer_handshake(app.server->stream_url() + "?token=" + t, &role, &why);
        return !opened && why.find("403") != std::string::npos;
    };
    CHECK(refused(s.token));
    CHECK(refused(s.asset_token));
    CHECK(refused(app.server->issue_launch_code()));
}

TEST_CASE("api: a command's body is a JSON object, checked without building it") {
    using caliper_api::BodyShape;
    using caliper_api::body_shape;
    for (const char* obj : {"{}", " { } ", "{\"a\":1}", "{\"a\":[1,-2.5e+3,true,false,null,\"x\\u00e9\\n\"]}",
                            "{\"emoji\":\"\\ud83d\\ude00\"}", "{\"a\":{\"b\":{}}}", "\t{\"k\":0}\r\n"}) {
        CAPTURE(obj);
        CHECK(body_shape(obj) == BodyShape::Object);
    }
    for (const char* other : {"[]", "1", "\"s\"", "null", "true", "[{}]"}) {
        CAPTURE(other);
        CHECK(body_shape(other) == BodyShape::NotObject);
    }
    for (const char* bad : {"", " ", "{", "{\"a\"}", "{\"a\":}", "{\"a\":1,}", "{'a':1}", "{\"a\":01}", "{\"a\":1.}",
                            "{\"a\":.5}", "{\"a\":+1}", "{\"a\":NaN}", "{\"a\":tru}", "{} {}", "{\"a\":\"\\x\"}",
                            "{\"a\":\"\\ud800\"}", "{\"a\":\"\\udc00\"}", "{\"a\":\"\\u12g4\"}", "{a:1}",
                            "{\"a\":[1 2]}"}) {
        CAPTURE(bad);
        CHECK(body_shape(bad) == BodyShape::NotJson);
    }
    CHECK(body_shape(std::string("{\"a\":\"\x01\"}")) == BodyShape::NotJson);    // a raw control character
    CHECK(body_shape(std::string("{\"a\":\"\xff\"}")) == BodyShape::NotJson);    // not UTF-8
    std::string deep(64, '[');
    deep += std::string(64, ']');
    CHECK(body_shape("{\"a\":" + std::string(63, '[') + std::string(63, ']') + "}") == BodyShape::Object);
    CHECK(body_shape("{\"a\":" + deep + "}") == BodyShape::TooDeep);
}

TEST_CASE("api: each token stands for a connection of its own, which no request and no restart repeats") {
    caliper_api::Options o;
    o.mcp_token = "api_mcp_token-0123456789abcdefghij";
    o.viewer_token = "api_viewer_token-0123456789abcdef";
    std::vector<std::string> seen;
    // Two servers with the same options, as before and after a restart.
    for (int run = 0; run < 2; ++run) {
        FakeApp app(o);
        auto gw = std::make_shared<FakeGateway>();
        app.server->set_command_gateway(gw);
        const uint16_t port = app.port();
        auto connection_of = [&](const std::string& token) {
            const Response r = http(port, "POST", "/v0/commands/blueprint.get",
                                    bearer(token) + "Content-Type: application/json\r\nContent-Length: 2\r\n", {}, "{}");
            REQUIRE(r.status == 200);
            std::lock_guard<std::mutex> g(gw->mu);
            return gw->requests.back().connection;
        };
        std::vector<std::string> tokens{kToken, o.viewer_token};
        for (int i = 0; i < 2; ++i) {
            tokens.push_back(app.server->issue_token("mcp"));
            tokens.push_back(app.server->issue_token("agent", "chat"));
            // The exchange of a launch code gives the token of a browser page,
            // and the next code ends that session.
            const std::string token = exchange_code(port, app.server->issue_launch_code()).token;
            seen.push_back(connection_of(token));
            CHECK(connection_of(token) == seen.back());
        }
        for (const std::string& token : tokens) {
            seen.push_back(connection_of(token));
            CHECK(connection_of(token) == seen.back());
            CHECK(seen.back() != token);
        }
        // Each outside client reads this token, thus it identifies none.
        CHECK(connection_of(o.mcp_token).empty());
    }
    CHECK(std::count(seen.begin(), seen.end(), std::string()) == 0);
    CHECK(std::set<std::string>(seen.begin(), seen.end()).size() == seen.size());
}

TEST_CASE("api: the answer of a command carries its number beside the envelope") {
    FakeApp app(caliper_api::Options{});
    auto gw = std::make_shared<FakeGateway>();
    app.server->set_command_gateway(gw);
    Response set = post_command(app.port(), "state.set", "{}");
    CHECK(set.status == 200);
    CHECK(set.headers["x-caliper-completed"] == "1");
    CHECK(set.body.find("completed") == std::string::npos);
    // A command with no number has no header.
    CHECK(post_command(app.port(), "events.wait", "{}").headers.count("x-caliper-completed") == 0);
    app.server->set_command_gateway(nullptr);
}

TEST_CASE("api: the command endpoints hand requests to the gateway on the frame thread, with every refusal") {
    caliper_api::Options o;
    o.mcp_token = "api_mcp_token-0123456789abcdefghij";
    const std::string mcp = o.mcp_token;
    FakeApp app(o);
    const uint16_t port = app.port();
    const std::string agent = app.server->issue_token("agent");
    // A command with another token than the session token.
    auto post_as = [&](const std::string& token, const std::string& name, const std::string& b,
                       const std::string& extra = {}) {
        return http(port, "POST", "/v0/commands/" + name,
                    bearer(token) + "Content-Type: application/json\r\nContent-Length: " + std::to_string(b.size()) +
                        "\r\n" + extra,
                    {}, b);
    };
    // No gateway: 404, as for any path the API does not serve.
    CHECK(http(port, "GET", "/v0/commands", bearer()).status == 404);
    CHECK(post_command(port, "blueprint.get", "{}").status == 404);
    CHECK(http(port, "GET", "/v0/approvals/ap-1", bearer()).status == 404);

    auto gw = std::make_shared<FakeGateway>();
    app.server->set_command_gateway(gw);
    Response table = http(port, "GET", "/v0/commands", bearer());
    CHECK(table.status == 200);
    CHECK(table.body == "{\"commands\":[],\"version\":0}");
    CHECK(http(port, "GET", "/v0/commands?token=" + kToken).status == 200);

    const std::string args = "{\"id\": \"heat\", \"patch\": {\"title\": \"Entropy\"}}";
    Response r = post_as(mcp, "panel.patch", args, "X-Caliper-Group: turn-7\r\nX-Caliper-Preview: try-2\r\n");
    CHECK(r.status == 200);
    CHECK(r.headers["content-type"] == "application/json");
    Json env = parse_json(r.body);
    CHECK(env.find("ok")->as_bool());
    CHECK(env.find("id")->as_string().rfind("api-", 0) == 0);
    CHECK(env.find("result")->find("name")->as_string() == "panel.patch");
    CHECK(env.find("result")->find("origin")->as_string() == "mcp");
    CHECK(env.find("result")->find("group")->as_string() == "turn-7");
    CHECK(env.find("result")->find("preview")->as_string() == "try-2");
    CHECK(env.find("result")->find("args")->as_string() == args);
    REQUIRE(gw->submitted() == 1);
    CHECK(gw->threads[0] == app.frame.get_id());
    // From api the command answers at once when it needs approval; agent waits as mcp does.
    CHECK(post_command(port, "blueprint.get", "{}").status == 200);
    CHECK(post_as(agent, "blueprint.get", "{}").status == 200);
    REQUIRE(gw->submitted() == 3);
    CHECK(gw->requests[1].origin == "api");
    CHECK(gw->requests[1].group.empty());
    CHECK(gw->requests[1].preview.empty());
    CHECK(gw->requests[2].origin == "agent");
    // A body that is JSON but not an object, or too deep, is the command layer's
    // invalid_args with 200; the gateway never sees it.
    for (const std::string& body : {std::string("[1,2]"), "{\"a\":" + std::string(70, '[') + std::string(70, ']') + "}"}) {
        Response bad = post_command(port, "blueprint.get", body);
        CHECK(bad.status == 200);
        Json e = parse_json(bad.body);
        CHECK_FALSE(e.find("ok")->as_bool());
        CHECK(e.find("error")->find("code")->as_string() == "command.invalid_args");
        CHECK(e.find("error")->find("where")->as_string() == "args");
    }
    // The approval of an api call.
    Response look = http(port, "GET", "/v0/approvals/ap-9", bearer());
    CHECK(look.status == 200);
    CHECK(look.body == "{\"approval\":\"ap-9\",\"result\":null,\"state\":\"unknown\"}");
    CHECK(gw->lookups.size() == 1);
    CHECK(http(port, "GET", "/v0/approvals/a%2Fb", bearer()).status == 400);

    // Refusals; none reaches the command layer. A request with the token and
    // a length within 1 MiB has its body read before it is refused; the others
    // are refused from the head, and these tests send no body with them.
    const std::string body = "{}";
    // A claim of the app's own origins is ignored: the command runs as its
    // token's, api here, and reaches the gateway as such.
    CHECK(post_command(port, "blueprint.get", body, "X-Caliper-Origin: ui\r\n").status == 200);
    CHECK(post_command(port, "blueprint.get", body, "X-Caliper-Origin: builder\r\n").status == 200);
    REQUIRE(gw->submitted() == 5);
    CHECK(gw->requests[3].origin == "api");
    CHECK(gw->requests[4].origin == "api");
    CHECK(post_command(port, "blueprint.get", body, "X-Caliper-Preview: a\r\nX-Caliper-Preview: b\r\n").status == 400);
    CHECK(http(port, "POST", "/v0/commands/blueprint.get", bearer() + "Content-Type: text/plain\r\nContent-Length: 2\r\n",
               {}, body).status == 415);
    CHECK(http(port, "POST", "/v0/commands/blueprint.get", "Content-Type: application/json\r\nContent-Length: 2\r\n")
              .status == 401);
    CHECK(http(port, "POST", "/v0/commands/blueprint.get", bearer() + "Content-Type: application/json\r\n", {}, "").status ==
          411);
    CHECK(http(port, "POST", "/v0/commands/blueprint.get",
               bearer() + "Content-Type: application/json\r\nTransfer-Encoding: chunked\r\n", {}, "").status == 501);
    // Over 1 MiB: refused from the head, without reading the body.
    Response big = http(port, "POST", "/v0/commands/blueprint.get", json_head(size_t(1) << 21));
    CHECK(big.status == 413);
    CHECK(parse_json(big.body).find("error")->as_string().find("1 MiB") != std::string::npos);
    CHECK(post_command(port, "blueprint.get", "{\"a\":").status == 400);
    CHECK(post_command(port, "blueprint.get", "").status == 400);
    CHECK(http(port, "POST", "/v0/commands/blueprint.get", json_head(2), "evil.example:1").status == 403);
    CHECK(http(port, "POST", "/v0/commands/blueprint.get", json_head(2, "Origin: https://evil.example\r\n")).status == 403);
    CHECK(http(port, "GET", "/v0/commands/blueprint.get", bearer()).status == 405);
    CHECK(gw->submitted() == 5);
    // A body of exactly 1 MiB is read and handed over.
    std::string mib = "{\"text\":\"" + std::string((size_t(1) << 20) - 11, 'x') + "\"}";
    REQUIRE(mib.size() == size_t(1) << 20);
    CHECK(post_command(port, "blueprint.set_text", mib).status == 200);
    REQUIRE(gw->submitted() == 6);
    CHECK(gw->requests[5].args == mib);
    // Other endpoints still refuse a body.
    CHECK(http(port, "POST", "/v0/instruments/ai.caliperapp.hello-world/launch", bearer() + "Content-Length: 2\r\n", {}, body)
              .status == 413);

    // An incomplete request belongs to the workspace that accepted its head.
    const auto partial = open_socket(port);
    REQUIRE(partial != (int)-1);
    const std::string head = "POST /v0/commands/blueprint.new HTTP/1.1\r\nHost: 127.0.0.1:" +
                             std::to_string(port) + "\r\n" + json_head(body.size()) + "\r\n{";
    REQUIRE(::send(partial, head.data(), (int)head.size(), 0) == (int)head.size());
    // The hub serves this later request while it waits for the first body.
    REQUIRE(http(port, "GET", "/v0/info", bearer()).status == 200);
    auto replacement = std::make_shared<FakeGateway>();
    app.server->set_command_gateway(replacement);
    REQUIRE(::send(partial, "}", 1, 0) == 1);
    const auto changed = parse_response(read_all(partial));
    ::close(partial);
    CHECK(changed.status == 409);
    CHECK(replacement->submitted() == 0);

    // Clearing the gateway makes the endpoints 404 again.
    app.server->set_command_gateway(nullptr);
    CHECK(post_command(port, "blueprint.get", body).status == 404);
}

TEST_CASE("api: a held command blocks neither the stream nor API v0, and held commands are bounded") {
    caliper_api::Options o;
    o.max_commands = 2;
    FakeApp app(o);
    const uint16_t port = app.port();
    auto gw = std::make_shared<FakeGateway>();
    gw->release->store(false);
    app.server->set_command_gateway(gw);

    const int a = send_command(port, "loader.delete", "{\"id\":\"x\"}", "X-Caliper-Origin: mcp\r\n");
    const int b = send_command(port, "loader.delete", "{\"id\":\"y\"}", "X-Caliper-Origin: agent\r\n");
    REQUIRE_MESSAGE(wait_until([&] { return app.server->stats().commands_held == 2; },
                               [&] { return sock_readable(a) || sock_readable(b); }),
                    "a command was answered or closed before both were held");
    // Everything else is served meanwhile.
    CHECK(http(port, "GET", "/v0/info", bearer()).status == 200);
    CHECK(http(port, "GET", "/v0/instruments", bearer()).status == 200);
    CHECK(http(port, "GET", "/v0/commands", bearer()).status == 200);
    CHECK(http(port, "GET", "/v0/approvals/ap-1", bearer()).status == 200);
    std::string role, why;
    CHECK_MESSAGE(viewer_handshake("ws://127.0.0.1:" + std::to_string(port) + "/v3/stream?token=" + kToken, &role, &why),
                  why);
    // A third command is refused while two are held.
    Response busy = post_command(port, "blueprint.get", "{}");
    CHECK(busy.status == 503);
    CHECK(busy.headers["retry-after"] == "1");
    // Released, both are answered.
    gw->release->store(true);
    const Response ra = parse_response(read_all(a)), rb = parse_response(read_all(b));
    ::close(a);
    ::close(b);
    CHECK(ra.status == 200);
    CHECK(rb.status == 200);
    CHECK(parse_json(ra.body).find("result")->find("args")->as_string() == "{\"id\":\"x\"}");
    CHECK(app.server->stats().commands_held == 0);
}

TEST_CASE("api: a command and an approval lookup wait for the frame and stop answers a held command") {
    auto o = frame_options();
    o.frame_timeout_ms = 300;
    caliper_api::Server server(o);
    auto gw = std::make_shared<FakeGateway>();
    server.set_command_gateway(gw);
    std::string err;
    REQUIRE_MESSAGE(server.start(&err), err);
    const uint16_t port = server.port();
    const int command = send_command(port, "blueprint.get", "{}", {});
    queued(server, command, 1);
    const int lookup = send_request(port, "GET /v0/approvals/ap-1");
    queued(server, lookup, 2);
    // The later capture proves that the hub checked both waits before the frame took them.
    CHECK(http(port, "GET", "/v0/capture.png", bearer()).status == 504);
    CHECK(gw->submitted() == 0);
    CHECK(gw->lookups.empty());
    server.take();
    const Response result = answer(command);
    const Response approval = answer(lookup);
    CHECK(result.status == 200);
    CHECK(result.body.find("blueprint.get") != std::string::npos);
    CHECK(approval.status == 200);
    CHECK(approval.body.find("ap-1") != std::string::npos);

    gw->release->store(false);
    const int a = send_command(port, "loader.delete", "{\"id\":\"x\"}", "X-Caliper-Origin: mcp\r\n");
    queued(server, a, 1);
    server.take();
    REQUIRE(server.stats().commands_held == 1);
    CHECK(http(port, "GET", "/v0/capture.png", bearer()).status == 504);
    CHECK(server.stats().commands_held == 1);
    server.stop();
    const Response r = answer(a);
    CHECK(r.status == 503);
    CHECK(r.body.find("closing") != std::string::npos);
}

TEST_CASE("api: stopping sends the answer of each command that has one, and waits for no client") {
    // The frame thread and the hub find no answer, as after the last frame of an app. Only the stop can send it.
    auto app = std::make_unique<FakeApp>();
    auto gw = std::make_shared<FakeGateway>();
    gw->reader = std::this_thread::get_id();
    SUBCASE("a small answer") {}
    // The client reads nothing before the stop returns, and the sockets cannot hold the whole answer.
    SUBCASE("an answer that fills the socket") {
        gw->envelope = "{\"text\":\"" + std::string(64u << 20, 'x') + "\"}";
    }
    app->server->set_command_gateway(gw);
    const int a = send_command(app->port(), "events.wait", "{}", "X-Caliper-Origin: mcp\r\n");
    REQUIRE_MESSAGE(
        wait_until([&] { return app->server->stats().commands_held == 1; }, [&] { return sock_readable(a); }),
        "the command was answered or closed before it was held");
    app.reset();
    const Response r = parse_response(read_all(a));
    ::close(a);
    REQUIRE_MESSAGE(r.status == 200, r.body.substr(0, 200));
    if (gw->envelope.empty()) CHECK(parse_json(r.body).find("result")->find("name")->as_string() == "events.wait");
    else CHECK(r.body.size() < gw->envelope.size());
}

TEST_CASE("api: a late frame answers commands launches and lists") {
    auto o = frame_options();
    // Zero puts the deadline at admission. Only a capture or page snapshot can expire on the next tick.
    o.frame_timeout_ms = 0;
    caliper_api::Server server(o);
    auto gw = std::make_shared<FakeGateway>();
    server.set_command_gateway(gw);
    std::string err;
    REQUIRE_MESSAGE(server.start(&err), err);
    const uint16_t port = server.port();
    int fd = -1;
    std::string expected;
    SUBCASE("command") {
        fd = send_command(port, "catalog.list", "{}", {});
        expected = "catalog.list";
    }
    SUBCASE("launch") {
        fd = send_request(port, "POST /v0/instruments/ai.caliperapp.hello-world/launch");
        expected = "app.launch";
    }
    SUBCASE("list") {
        fd = send_request(port, "GET /v0/instruments");
        expected = R"({"instruments":[]})";
    }
    queued(server, fd, 1);
    REQUIRE(post_command(port, "page.snapshot", "{}").status == 504);
    CHECK(gw->submitted() == 0);
    const auto calls = server.take();
    for (const auto& call : calls) server.reply(call.ticket, 200, R"({"instruments":[]})");
    const Response r = answer(fd);
    REQUIRE(r.status == 200);
    CHECK(r.body.find(expected) != std::string::npos);
    CHECK(server.stats().timeouts == 1);
    CHECK(server.stats().pending == 0);
}

TEST_CASE("api: stop answers a request that still waits for the frame") {
    caliper_api::Server server(frame_options());
    std::string err;
    REQUIRE_MESSAGE(server.start(&err), err);
    const int fd = send_request(server.port(), "GET /v0/instruments");
    queued(server, fd, 1);
    server.stop();
    const Response r = answer(fd);
    CHECK(r.status == 503);
    CHECK(r.body.find("closing") != std::string::npos);
}

TEST_CASE("api: eight disconnected clients release the frame queue without execution") {
    const auto o = frame_options();
    caliper_api::Server server(o);
    auto gw = std::make_shared<FakeGateway>();
    server.set_command_gateway(gw);
    std::string err;
    REQUIRE_MESSAGE(server.start(&err), err);
    const uint16_t port = server.port();
    std::vector<int> clients;
    // Fill both queues up to their shared limit.
    REQUIRE(o.max_pending == 8);
    while (clients.size() < o.max_pending) {
        const int fd = clients.size() % 2 ? send_command(port, "catalog.list", "{}", {})
                                          : send_request(port, "GET /v0/instruments");
        clients.push_back(fd);
        queued(server, fd, clients.size());
    }
    Response busy = http(port, "GET", "/v0/instruments", bearer());
    CHECK(busy.status == 503);
    CHECK(busy.headers["retry-after"] == "1");
    for (int fd : clients) ::close(fd);
    while (server.stats().pending) std::this_thread::yield();
    // Let the hub finish the tick that removed the request before we read its counters.
    REQUIRE(http(port, "GET", "/v0/info", bearer()).status == 200);
    CHECK(server.stats().timeouts == 0);
    const int next = send_command(port, "blueprint.get", "{}", {});
    queued(server, next, 1);
    CHECK(server.take().empty());
    CHECK(answer(next).status == 200);
    REQUIRE(gw->submitted() == 1);
    CHECK(gw->requests.front().name == "blueprint.get");
}

TEST_CASE("api: a held command keeps its place after its client disconnects") {
    caliper_api::Server server(frame_options());
    auto gw = std::make_shared<FakeGateway>();
    gw->release->store(false);
    server.set_command_gateway(gw);
    std::string err;
    REQUIRE_MESSAGE(server.start(&err), err);
    const auto port = server.port();
    const int command = send_command(port, "blueprint.new", "{}", {});
    queued(server, command, 1);
    server.take();
    REQUIRE(server.stats().commands_held == 1);

    // Only the first PendingCommand keeps this release flag alive.
    std::weak_ptr<std::atomic<bool>> release = gw->release;
    gw->release = std::make_shared<std::atomic<bool>>(false);
    const int reader = send_command(port, "events.wait", "{}", {});
    queued(server, reader, 2);
    server.take();
    REQUIRE(server.stats().commands_held == 2);
    ::close(command);
    ::close(reader);
    while (server.stats().commands_held == 2) std::this_thread::yield();
    // Let the hub finish the tick that released the reader.
    REQUIRE(http(port, "GET", "/v0/info", bearer()).status == 200);
    CHECK(server.stats().commands_held == 1);
    const auto flag = release.lock();
    REQUIRE(flag != nullptr);
    flag->store(true);
    server.take();
    CHECK(server.stats().commands_held == 0);
}

// ---- the window's captures (api/window_captures.h) --------------------------------------
namespace {
// A renderer whose window read-back the test scripts: requests are counted, and
// poll() returns what `next` says.
struct ScriptedRenderer final : caliper_host::HostRenderer {
    bool supported = true;
    int requests = 0;
    WindowCapture next = WindowCapture::Pending;
    int w = 3, h = 2;
    bool init(GLFWwindow*) override { return true; }
    void new_frame() override {}
    void render(int, int) override {}
    void shutdown() override {}
    const char* name() const override { return "scripted"; }
    uint64_t tex_create_rgba8(int, int) override { return 0; }
    bool tex_upload_rgba8(uint64_t, const void*, int, int) override { return false; }
    void retire_texture(uint64_t) override {}
    uint64_t tex_imtexture_id(uint64_t) override { return 0; }
    bool tex_update_from_device(uint64_t, const CaliperTensor&, const uint32_t*, float, float) override {
        return false;
    }
    void window_hints() override {}
    bool window_capture_supported() const override { return supported; }
    bool page_only = false;
    bool window_capture_request(PageDraw page) override {
        page_only = bool(page);
        if (!supported) return false;
        ++requests;
        return true;
    }
    WindowCapture window_capture_poll(std::vector<uint8_t>* rgba, int* pw, int* ph) override {
        if (next == WindowCapture::Ready) {
            rgba->assign((size_t)w * (size_t)h * 4, 7);
            *pw = w;
            *ph = h;
        }
        return next;
    }
};
}  // namespace

TEST_CASE("api: a capture in the window waits for the read-back of a presented frame, never the frame loop") {
    ScriptedRenderer r;
    caliper_host::WindowCaptures caps;
    std::vector<std::pair<uint64_t, std::string>> answers;   // ticket, "WxH" or "status: reason"
    auto done = [&](uint64_t t, uint32_t w, uint32_t h, std::vector<uint8_t> rgba) {
        CHECK(rgba.size() == (size_t)w * h * 4);
        answers.emplace_back(t, std::to_string(w) + "x" + std::to_string(h));
    };
    auto fail = [&](uint64_t t, int status, const std::string& why) {
        answers.emplace_back(t, std::to_string(status) + ": " + why);
    };
    auto page = []() -> ImDrawData* { return nullptr; };
    // The same frame can receive requests from two audiences.
    caps.add(1, caliper_api::CaptureContent::window);
    caps.add(2, caliper_api::CaptureContent::window);
    caps.add(3, caliper_api::CaptureContent::page);
    caps.before_frame(r, fail, page);
    CHECK(r.requests == 1);
    // Still copying: nothing answered, nothing waited for. No frame has drawn the page capture yet.
    CHECK(caps.after_frame(r, done, fail) == std::vector<uint64_t>{3});
    CHECK(answers.empty());
    CHECK_FALSE(r.page_only);
    caps.before_frame(r, fail, page);
    CHECK(r.requests == 1);
    r.next = caliper_host::HostRenderer::WindowCapture::Ready;
    caps.after_frame(r, done, fail);
    REQUIRE(answers.size() == 2);
    CHECK(answers[0] == std::make_pair(uint64_t(1), std::string("3x2")));
    CHECK(answers[1] == std::make_pair(uint64_t(2), std::string("3x2")));
    CHECK(caps.pending() == 1);
    caps.before_frame(r, fail, page);
    CHECK(r.requests == 2);
    CHECK(r.page_only);
    r.next = caliper_host::HostRenderer::WindowCapture::Failed;
    caps.after_frame(r, done, fail);
    REQUIRE(answers.size() == 3);
    CHECK(answers[2].first == 3);
    CHECK(answers[2].second.rfind("500: could not read the window's frame back from the scripted renderer", 0) == 0);
    CHECK(caps.pending() == 0);
    // A renderer that cannot read its window back answers 501 with the reason.
    r.supported = false;
    caps.add(4, caliper_api::CaptureContent::page);
    caps.before_frame(r, fail, page);
    REQUIRE(answers.size() == 4);
    CHECK(answers[3].second == "501: " + caliper_host::WindowCaptures::unsupported("scripted"));
    CHECK(answers[3].second.find("caliper shot --api") != std::string::npos);
    CHECK(caps.pending() == 0);
}

TEST_CASE("api: a capture that no frame draws ends at the frame deadline") {
    auto o = frame_options();
    o.frame_timeout_ms = 1000;
    caliper_api::Server server(std::move(o));
    std::string err;
    REQUIRE_MESSAGE(server.start(&err), err);
    const uint16_t port = server.port();
    // The window gets no drawable, thus the request stays armed on each frame.
    ScriptedRenderer r;
    r.next = caliper_host::HostRenderer::WindowCapture::Armed;
    caliper_host::WindowCaptures caps;
    const auto frame = [&] {
        for (const caliper_api::Call& c : server.take())
            if (c.kind == caliper_api::Call::Kind::Capture) caps.add(c.ticket, caliper_api::capture_content(c.origin));
        const auto fail = [&](uint64_t t, int status, const std::string& why) {
            server.reply(t, status, caliper_api::error_json(why));
        };
        caps.before_frame(r, fail, [] { return (ImDrawData*)nullptr; });
        const auto done = [&](uint64_t t, uint32_t w, uint32_t h, std::vector<uint8_t> rgba) {
            server.reply_capture(t, w, h, std::move(rgba));
        };
        for (const uint64_t t : caps.after_frame(r, done, fail)) server.return_capture(t);
        std::this_thread::yield();
    };
    const int capture = send_request(port, "GET /v0/capture.png");
    while (caps.pending() == 0 && !sock_readable(capture)) frame();
    REQUIRE_MESSAGE(caps.pending() == 1, "the capture ended before a frame took it");
    // The window never draws the later captures either. After the first 504 the deadline of the capture has passed, and the
    // second 504 proves that the server checked the deadlines again.
    for (int i = 0; i < 2; ++i) {
        const int later = send_request(port, "GET /v0/capture.png");
        while (!sock_readable(later)) frame();
        const Response unanswered = parse_response(read_all(later));
        ::close(later);
        CHECK(unanswered.status == 504);
    }
    server.stop();
    const Response ended = parse_response(read_all(capture));
    ::close(capture);
    CHECK_MESSAGE(ended.status == 504, ended.body);
}

// ---- caliper shot --api as a process ------------------------------------------------------
// Runs the caliper executable named by CALIPER_TEST_CALIPER_EXE (the ctest
// entry caliper_cli_api sets it, and CALIPER_TEST_INSTRUMENTS to the build's
// instruments folder) as `caliper shot --api`: no window, the page drawn into the
// offscreen canvas. Without a GPU, shot cannot draw and the run is reported
// as skipped, as the shot tests do. POSIX only (it sends a signal).
// The launches of these process tests use the token of api.json. No person can
// decide a card there, so the app data holds the mode Allow all for MCP clients.
void allow_mcp_launches(const std::string& data) {
    const fs::path file = fs::path(data) / "agent-permissions.json";
    fs::create_directories(data);
    std::ofstream(file) << "{\"version\": 1, \"modes\": {\"mcp\": \"allow_all\"}, \"rules\": []}";
    fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write);
}

#ifdef CALIPER_TESTS_NO_BUILDER
// The launch route runs the command app.launch, thus an app without a command layer refuses it.
static void check_launch_without_commands(const Response& r) {
    CHECK(r.status == 404);
    CHECK_MESSAGE(r.body.find("this app has no command layer") != std::string::npos, r.body);
}
#endif

// Sends a call that waits for the end of the session, and returns its socket. The frame thread takes the calls in
// their order, thus the answer of the second call shows that the first one waits. An app without a command layer
// refuses both.
static int wait_for_session_end(uint16_t port, const std::string& token) {
    const int waits = send_command(port, "events.wait", R"({"kinds":["session"],"follow":true})", {}, token);
    const int now = send_command(port, "events.wait", R"({"snapshot":true})", {}, token);
    const Response r = parse_response(read_all(now));
    ::close(now);
#ifdef CALIPER_TESTS_NO_BUILDER
    REQUIRE(r.status == 404);
#else
    REQUIRE_MESSAGE(r.status == 200, r.body);
#endif
    return waits;
}

// The process that ended gave the last event of its session, and not a refusal.
static void check_session_end(int fd) {
    const Response r = parse_response(read_all(fd));
    ::close(fd);
#ifdef CALIPER_TESTS_NO_BUILDER
    CHECK(r.status == 404);
#else
    REQUIRE_MESSAGE(r.status == 200, r.body);
    const Json reply = parse_json(r.body);
    REQUIRE_MESSAGE(reply.find("ok")->as_bool(), r.body);
    const auto& events = reply.find("result")->find("events")->items();
    REQUIRE(events.size() == 1);
    CHECK(events[0].find("kind")->as_string() == "session");
    CHECK(events[0].find("end")->as_string() == "shutdown");
#endif
}

// Reads to the start line of the server. False after a skip message when the machine has no GPU for the shot.
static bool shot_can_draw(Proc& p) {
    if (p.read_until("[api] Caliper API on ") || p.text.find("shot cannot draw offscreen") == std::string::npos) return true;
    const char* require = std::getenv("CALIPER_REQUIRE_GPU");
    REQUIRE_MESSAGE(!(require && std::string(require) == "1"), p.text);
    MESSAGE("caliper shot --api: run skipped: no GPU");
    return false;
}

TEST_CASE("api: caliper shot --api serves every endpoint as a process and stops on SIGTERM") {
    const char* exe = std::getenv("CALIPER_TEST_CALIPER_EXE");
    const char* instruments = std::getenv("CALIPER_TEST_INSTRUMENTS");
    if (!exe || !*exe || !instruments || !*instruments) {
        MESSAGE("CALIPER_TEST_CALIPER_EXE or CALIPER_TEST_INSTRUMENTS is not set: run the ctest entry caliper_cli_api");
        return;
    }
    TempDir t("process");
    const std::string data = t.str("data");
    allow_mcp_launches(data);
    const std::string out_png = t.str("shot.png");
    // The person's session token comes from a file only its owner can read
    // (--api-token-file), and the process never prints it.
    Proc p;
    REQUIRE(p.start(exe,
                    caliper_test::with_api(t.path, {"shot", "--instruments", instruments, "--launch", "ai.caliperapp.hello-world",
                                                    "--size", "640x400", "--frames", "36000", "--out", out_png}),
                    {"CALIPER_DATA_DIR=" + data}));
    if (!shot_can_draw(p)) return;
    REQUIRE_MESSAGE(p.text.find("[api] Caliper API on ") != std::string::npos, p.text);

    const std::string token_file = caliper_test::api_token_file(t.path).string();
    const std::string person = caliper_test::api_token(t.path);
    REQUIRE(caliper_net::valid_token(person));

    // The API file: owner only, with the port and the outside agents' token
    // (mcp), never the person's token.
    const std::string api_file = (fs::path(data) / "api.json").string();
    REQUIRE(fs::exists(api_file));
    CHECK((fs::status(api_file).permissions() & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none);
    std::ifstream af(api_file);
    const std::string api_text((std::istreambuf_iterator<char>(af)), std::istreambuf_iterator<char>());
    const Json api = parse_json(api_text);
    uint64_t port64 = 0;
    REQUIRE(api.find("port")->get_u64(&port64));
    const uint16_t port = (uint16_t)port64;
    const std::string token = api.find("token")->as_string();
    CHECK(caliper_net::valid_token(token));
    CHECK(api.find("url")->as_string() == "http://127.0.0.1:" + std::to_string(port) + "/v0");
    CHECK(api.find("stream_url")->as_string() == "ws://127.0.0.1:" + std::to_string(port) + "/v3/stream");
    // The start line names the token's file, not the token.
    const std::string line = "[api] Caliper API on http://127.0.0.1:" + std::to_string(port) +
                             "/v0 with the session token from " + token_file + " (agents read " + api_file +
                             ", whose commands are reviewed)";
    CHECK_MESSAGE(p.text.find(line) != std::string::npos, p.text);
    // The second line names the file that holds the link of the browser viewer.
    const Json* viewer_url = api.find("blueprint_url");
    std::string viewer;
    if (viewer_url) {
        const std::string link = "[api] Instruments in a browser: the link is blueprint_url in " + api_file + "\n";
        while (p.text.find("[api] Instruments in a browser") == std::string::npos && !p.eof) p.read_some(-1);
        CHECK(p.text.find(link) != std::string::npos);
        viewer = viewer_url->as_string().substr(viewer_url->as_string().find("token=") + 6);
        CHECK(caliper_net::valid_token(viewer));
    }
    CHECK(person != token);
    CHECK(api_text.find(person) == std::string::npos);

    // info
    Response info = http(port, "GET", "/v0/info", bearer(token));
    REQUIRE(info.status == 200);
    const Json ij = parse_json(info.body);
    CHECK_FALSE(ij.find("host")->as_string().empty());
    int64_t epoch = 0;
    CHECK(ij.find("abi_epoch")->get_i64(&epoch));
    CHECK(epoch == CALIPER_ABI_EPOCH);
    CHECK(ij.find("services")->size() > 0);
    CHECK(ij.has("sdk"));

    // instruments: the shot's instrument is ACTIVE, the other one READY.
    auto status_of = [&](const std::string& id) {
        Response r = http(port, "GET", "/v0/instruments", bearer(token));
        REQUIRE(r.status == 200);
        const Json j = parse_json(r.body);
        for (const Json& e : j.find("instruments")->items())
            if (e.find("id")->as_string() == id) return e.find("status")->as_string();
        return std::string("absent");
    };
    CHECK(status_of("ai.caliperapp.hello-world") == "ACTIVE");
#ifndef CALIPER_TESTS_NO_TORCH_INSTRUMENTS
    CHECK(status_of("ai.caliperapp.mnist") == "READY");
#endif

    // capture: a PNG of the shot's size that is not one flat colour.
    auto capture = [&] {
        Response r = http(port, "GET", "/v0/capture.png?token=" + token);
        REQUIRE(r.status == 200);
        CHECK(r.headers["content-type"] == "image/png");
        int w = 0, h = 0, n = 0;
        unsigned char* px = stbi_load_from_memory((const unsigned char*)r.body.data(), (int)r.body.size(), &w, &h, &n, 4);
        REQUIRE_MESSAGE(px != nullptr, stbi_failure_reason());
        std::unordered_set<uint32_t> colours;
        for (size_t i = 0; i < (size_t)w * (size_t)h; ++i) {
            const unsigned char* q = px + i * 4;
            colours.insert((uint32_t)q[0] | (uint32_t)q[1] << 8 | (uint32_t)q[2] << 16 | (uint32_t)q[3] << 24);
        }
        stbi_image_free(px);
        CHECK(w == 640);
        CHECK(h == 400);
        CHECK(colours.size() > 1);
        return colours.size();
    };
    capture();

    // launch: another instrument, the same one again, an unknown one.
#ifdef CALIPER_TESTS_NO_BUILDER
    check_launch_without_commands(http(port, "POST", "/v0/instruments/ai.caliperapp.hello-world/launch", bearer(token)));
    CHECK(status_of("ai.caliperapp.hello-world") == "ACTIVE");
#elif !defined(CALIPER_TESTS_NO_TORCH_INSTRUMENTS)
    Response launched = http(port, "POST", "/v0/instruments/ai.caliperapp.mnist/launch", bearer(token));
    REQUIRE_MESSAGE(launched.status == 200, launched.body);
    const Json lj = parse_json(launched.body);
    CHECK(lj.find("id")->as_string() == "ai.caliperapp.mnist");
    CHECK_FALSE(lj.find("already_open")->as_bool());
    CHECK(status_of("ai.caliperapp.mnist") == "ACTIVE");
    CHECK(status_of("ai.caliperapp.hello-world") == "READY");
    Response again = http(port, "POST", "/v0/instruments/ai.caliperapp.mnist/launch", bearer(token));
    REQUIRE_MESSAGE(again.status == 200, again.body);
    CHECK(parse_json(again.body).find("already_open")->as_bool());
#else
    Response again = http(port, "POST", "/v0/instruments/ai.caliperapp.hello-world/launch", bearer(token));
    REQUIRE_MESSAGE(again.status == 200, again.body);
    CHECK(parse_json(again.body).find("already_open")->as_bool());
#endif
    CHECK(http(port, "POST", "/v0/instruments/dev.example.nowhere/launch", bearer(token)).status == 404);
    CHECK(http(port, "POST", "/v0/instruments/ai.caliperapp.hello-world/launch?token=" + token).status == 401);
    CHECK(http(port, "GET", "/v0/instruments/ai.caliperapp.hello-world/launch", bearer(token)).status == 405);
    capture();

    // The stream's handshake on both paths: the app answers as the hub, to
    // the start line's token and to the API file's, which watches the stream
    // and may not control a run.
    for (const char* path : {"/v3/stream", "/v0/stream"}) {
        std::string role, why;
        REQUIRE_MESSAGE(viewer_handshake("ws://127.0.0.1:" + std::to_string(port) + path + "?token=" + person, &role, &why), why);
        CHECK(role == CALIPER_NET_ROLE_HUB);
        CHECK_MESSAGE(viewer_handshake("ws://127.0.0.1:" + std::to_string(port) + path + "?token=" + token, &role, &why), why);
    }

    // The native viewer (caliper-viewer --headless, the app's NetSource)
    // attaches through /v3/stream on the API port, unchanged, to a session that
    // a fake producer streams into the app.
    if (const char* viewer = std::getenv(caliper_env::kTestViewerExe); viewer && *viewer) {
        TinyProducer prod;
        prod.script = "run-" + person + ".py";   // a script can repeat the token in its name
        prod.view = "heat-" + person;            // and in the name of a view
        REQUIRE(prod.connect("ws://127.0.0.1:" + std::to_string(port) + "/v3/stream?token=" + person));
        while (!prod.welcomed && !prod.closed) prod.pump(10);
        REQUIRE(prod.welcomed);
        // The viewer writes the heat view to its dump folder at each new update. After the first
        // one, SIGTERM ends it gracefully, and it prints what it received.
        const std::string dump = t.str("viewer-dump");
        fs::create_directories(dump);
        Proc v;
        REQUIRE(v.start(viewer, {"--headless", "--url", "-", "--stats", "--data-dir", t.str("viewer-data"), "--dump-dir", dump},
                        {}, "ws://127.0.0.1:" + std::to_string(port) + "/v3/stream?token=" + person + "\n"));
        const std::string heat = dump + "/" + caliper_net::file_name_encode(prod.view) + ".json";
        while (!fs::exists(heat) && !v.exited() && !prod.closed) {
            prod.pump(5);
            v.read_some(0);
        }
        REQUIRE_MESSAGE(fs::exists(heat), v.text);
        REQUIRE(v.stop());
        while (!v.exited() && !prod.closed) {   // the producer serves the viewer until it ends
            prod.pump(5);
            v.read_some(0);
        }
        const int code = v.wait();
        CHECK_MESSAGE(code == 0, v.text);
        CHECK(v.text.find(person) == std::string::npos);
        CHECK(v.text.find("received session=tiny-producer script=ws://127.0.0.1:" + std::to_string(port) + "/v3/stream ") !=
              std::string::npos);
        const std::string received = "received view=(private) kind=heatmap updates=";
        const size_t at = v.text.find(received);
        REQUIRE(at != std::string::npos);
        CHECK(std::atoi(v.text.c_str() + at + received.size()) > 0);
        CHECK(prod.subscribes >= 1);
        // A bad link fails the viewer, and nothing it prints repeats the token. This token opens nothing.
        const std::string marker = "private_link_fixture_0123456789";
        for (const std::string bad : {"ws:///v3/stream?token=", "ws://127.0.0.1:99999/v3/stream?token="}) {
            Proc b;
            REQUIRE(b.start(viewer, {"--headless", "--url", bad + marker, "--exit-after", "3",
                                     "--data-dir", t.str("viewer-data")}, {}));
            const int bad_code = b.wait();
            CHECK_MESSAGE(bad_code == 2, b.text);
            CHECK_MESSAGE(b.text.find(marker) == std::string::npos, b.text);
            CHECK_MESSAGE(b.text.find(bad.substr(0, bad.find('?'))) != std::string::npos, b.text);
        }
        for (const std::string& input : {std::string(), marker + "\n", "ws://127.0.0.1:9/other?token=" + marker + "\n"}) {
            Proc b;
            REQUIRE(b.start(viewer, {"--headless", "--url", "-", "--data-dir", t.str("viewer-data")}, {}, input));
            const int bad_code = b.wait();
            CHECK_MESSAGE(bad_code == 2, b.text);
            CHECK(b.text == "caliper-viewer: --url - needs a valid stream link on stdin\n");
        }
    } else {
        MESSAGE("CALIPER_TEST_VIEWER_EXE is not set: the native viewer's attach through /v3/stream is not run");
    }

    // Refusals.
    CHECK(http(port, "GET", "/v0/info").status == 401);
    CHECK(http(port, "GET", "/v0/info", bearer(token), "evil.example:" + std::to_string(port)).status == 403);
    CHECK(http(port, "GET", "/v0/info", bearer(token) + "Origin: https://evil.example\r\n").status == 403);
    CHECK(http(port, "GET", "/", bearer(token)).status == 404);

    // SIGTERM ends the frames; the shot writes its image of the instrument it
    // shows and leaves neither the API file nor a listening socket.
    const int waits = wait_for_session_end(port, person);
    REQUIRE(p.stop());   // the app still runs when the test stops it
    CHECK(p.wait() == 0);
    check_session_end(waits);
#if !defined(CALIPER_TESTS_NO_TORCH_INSTRUMENTS) && !defined(CALIPER_TESTS_NO_BUILDER)
    const std::string expected_shot_id = "ai.caliperapp.mnist";
#else
    const std::string expected_shot_id = "ai.caliperapp.hello-world";
#endif
    CHECK_MESSAGE(p.text.find("wrote " + out_png + ": " + expected_shot_id + " at 640x400 after ") != std::string::npos, p.text);
    CHECK(fs::exists(out_png));
    CHECK_FALSE(fs::exists(api_file));
    CHECK(open_socket(port) == (int)-1);
    // The complete standard output and error hold no token: not the API file's
    // two, and not the person's.
    CHECK(p.text.find(token) == std::string::npos);
    CHECK(p.text.find(person) == std::string::npos);
    if (!viewer.empty()) CHECK(p.text.find(viewer) == std::string::npos);

    // A token file that other users can read is refused, as serve's
    // --token-file is, and the shot exits before it serves.
    fs::permissions(token_file, fs::perms::owner_read | fs::perms::owner_write | fs::perms::others_read);
    Proc q;
    REQUIRE(q.start(exe,
                    {"shot", "--instruments", instruments, "--launch", "ai.caliperapp.hello-world", "--size", "640x400",
                     "--frames", "36000", "--out", t.str("refused.png"), "--api", "--api-port", "0",
                     "--api-token-file", token_file},
                    {"CALIPER_DATA_DIR=" + data}));
    CHECK(q.wait() == 1);
    CHECK_MESSAGE(q.text.find("chmod 600") != std::string::npos, q.text);
    CHECK(q.text.find(person) == std::string::npos);
    CHECK_FALSE(fs::exists(api_file));

    // A SIGTERM during the start of the API, thus before the first frame, also gives an image and a clean
    // stop. The token file is a named pipe here, and the shot stands in its read until the test writes.
    const std::string held_token = t.str("held-token");
    const std::string held_png = t.str("held.png");
    REQUIRE(::mkfifo(held_token.c_str(), 0600) == 0);
    Proc held;
    REQUIRE(held.start(exe,
                       {"shot", "--instruments", instruments, "--launch", "ai.caliperapp.hello-world", "--size", "640x400",
                        "--frames", "36000", "--out", held_png, "--api", "--api-port", "0",
                        "--api-token-file", held_token},
                       {"CALIPER_DATA_DIR=" + data}));
    const int writer = ::open(held_token.c_str(), O_WRONLY | O_CLOEXEC);   // returns when the shot opens the pipe
    // This reader never reads. Without it, a write after the end of the shot raises SIGPIPE in the test.
    const int reader = ::open(held_token.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    REQUIRE(writer >= 0);
    REQUIRE(reader >= 0);
    REQUIRE(held.stop());
    const std::string token_line = person + "\n";
    CHECK(::write(writer, token_line.data(), token_line.size()) == (ssize_t)token_line.size());
    ::close(writer);
    ::close(reader);
    CHECK(held.wait() == 0);
    CHECK(held.text.find("wrote " + held_png + ": ai.caliperapp.hello-world at 640x400 after ") != std::string::npos);
    CHECK(held.text.find(" after 0 frames") == std::string::npos);
    CHECK(held.text.find(person) == std::string::npos);
    CHECK(fs::exists(held_png));
    CHECK_FALSE(fs::exists(api_file));
}

TEST_CASE("api: caliper shot --api serves without the API file that it cannot write, and ends when it cannot listen") {
    const char* exe = std::getenv("CALIPER_TEST_CALIPER_EXE");
    const char* instruments = std::getenv("CALIPER_TEST_INSTRUMENTS");
    if (!exe || !*exe || !instruments || !*instruments) {
        MESSAGE("CALIPER_TEST_CALIPER_EXE or CALIPER_TEST_INSTRUMENTS is not set: run the ctest entry caliper_cli_api");
        return;
    }
    TempDir t("unwritten-file");
    // A folder with content in the place of the API file refuses the write, and the data folder stays usable.
    const auto blocked = [&](const std::string& data) {
        const std::string file = (fs::path(t.str(data)) / "api.json").string();
        fs::create_directories(file + "/content");
        return file;
    };
    const auto warning = [](const std::string& file) {
        return "[api] cannot write " + file + "; outside agents cannot find the API\n";
    };
    std::vector<std::string> args =
        caliper_test::with_api(t.path, {"shot", "--instruments", instruments, "--launch", "ai.caliperapp.hello-world",
                                        "--size", "640x400", "--frames", "36000", "--out", t.str("shot.png")});
    const std::string file = blocked("data");
    const std::string start = "[api] Caliper API on http://127.0.0.1:";
    Proc p;
    REQUIRE(p.start(exe, args, {"CALIPER_DATA_DIR=" + t.str("data")}));
    if (!shot_can_draw(p)) return;
    const size_t at = p.text.find(start);
    REQUIRE_MESSAGE(at != std::string::npos, p.text);
    while (p.text.find('\n', at) == std::string::npos && !p.eof) p.read_some(-1);
    CHECK_MESSAGE(p.text.find(warning(file)) < at, p.text);
    const std::string port = std::to_string(std::atoi(p.text.c_str() + at + start.size()));
    CHECK_MESSAGE(p.text.find("agents read") == std::string::npos, p.text);
    CHECK(http((uint16_t)std::stoi(port), "GET", "/v0/info", bearer(caliper_test::api_token(t.path))).status == 200);

    // The same start on the port of the first process.
    *(std::find(args.begin(), args.end(), "--api-port") + 1) = port;
    const std::string busy_file = blocked("busy-data");
    Proc busy;
    REQUIRE(busy.start(exe, args, {"CALIPER_DATA_DIR=" + t.str("busy-data")}));
    CHECK_MESSAGE(busy.wait() == 1, busy.text);
    CHECK_MESSAGE(busy.text.find("caliper: cannot start Caliper API: ") != std::string::npos, busy.text);
    CHECK_MESSAGE(busy.text.find(warning(busy_file)) == std::string::npos, busy.text);

    REQUIRE(p.stop());
    CHECK_MESSAGE(p.wait() == 0, p.text);
    // The link of the browser viewer has no place without the file.
    CHECK_MESSAGE(p.text.find("[api] Instruments in a browser") == std::string::npos, p.text);
}

// ---- the app itself, hidden (--hidden), as a process -------------------------------------
// Runs the caliper executable as the app with its window never shown
// (--hidden: no Dock icon, no menu bar, no focus) and Caliper API on, with
// its data folder, user instruments folder and window size set for the test. A
// client reads the token from the API file and uses every endpoint; the
// capture shows only the instrument in the hidden window. SIGTERM
// closes the app normally. Without a GPU device the app does not start, and the
// run is reported as skipped.
namespace {
bool decode_png(const std::string& body, int* w, int* h, std::vector<uint8_t>* px) {
    int n = 0;
    unsigned char* p = stbi_load_from_memory((const unsigned char*)body.data(), (int)body.size(), w, h, &n, 4);
    if (!p) return false;
    px->assign(p, p + (size_t)*w * (size_t)*h * 4);
    stbi_image_free(p);
    return true;
}
}  // namespace

TEST_CASE("api: the hidden app serves every endpoint through its window and stops on SIGTERM") {
    const char* exe = std::getenv("CALIPER_TEST_CALIPER_EXE");
    const char* instruments = std::getenv("CALIPER_TEST_INSTRUMENTS");
    if (!exe || !*exe || !instruments || !*instruments) {
        MESSAGE("CALIPER_TEST_CALIPER_EXE or CALIPER_TEST_INSTRUMENTS is not set: run the ctest entry caliper_cli_app_hidden");
        return;
    }
    if (!caliper_test::app_executable()) return;
    TempDir t("app-hidden");
    const std::string data = t.str("data");
    fs::create_directories(t.str("user-instruments"));
    Proc p;
    allow_mcp_launches(data);
    const auto build_dir = fs::path(exe).parent_path();
    const auto fixtures = t.str("fixtures");
    fs::copy(build_dir / "test-instruments", fixtures, fs::copy_options::recursive);
    REQUIRE(p.start(exe, caliper_test::with_api(t.path, {"--hidden", "--instruments", instruments, "--instruments", fixtures}),
                    {"CALIPER_DATA_DIR=" + data, "CALIPER_USER_INSTRUMENTS_DIR=" + t.str("user-instruments"),
                     "CALIPER_WINDOW_SIZE=640x400", std::string(caliper_env::kThrowingWhere) + "=frame"}));
    const bool served = p.read_until("[api] Caliper API on ");
    if (!caliper_test::app_renderer_ready(p.text, served ? 0 : p.wait())) return;
    REQUIRE_MESSAGE(served, p.text);
    // Never shown, never focused, no Dock icon or menu bar.
    CHECK_MESSAGE(p.text.find("[hidden] the window is not shown (visible 0, focused 0, background policy 1") !=
                      std::string::npos,
                  p.text);

    // The token, read from the API file as a client reads it.
    const std::string api_file = (fs::path(data) / "api.json").string();
    REQUIRE(fs::exists(api_file));
    std::ifstream af(api_file);
    const Json api = parse_json(std::string((std::istreambuf_iterator<char>(af)), std::istreambuf_iterator<char>()));
    uint64_t port64 = 0;
    REQUIRE(api.find("port")->get_u64(&port64));
    const uint16_t port = (uint16_t)port64;
    const std::string token = api.find("token")->as_string();
    CHECK(api.find("stream_url")->as_string() == "ws://127.0.0.1:" + std::to_string(port) + "/v3/stream");

    Response info = http(port, "GET", "/v0/info", bearer(token));
    REQUIRE(info.status == 200);
    CHECK(parse_json(info.body).find("services")->size() > 0);
    auto status_of = [&](const std::string& id, std::string* reason = nullptr) {
        Response r = http(port, "GET", "/v0/instruments", bearer(token));
        REQUIRE(r.status == 200);
        const Json j = parse_json(r.body);
        for (const Json& e : j.find("instruments")->items()) {
            if (e.find("id")->as_string() != id) continue;
            if (reason) *reason = e.find("reason")->as_string();
            return e.find("status")->as_string();
        }
        return std::string("absent");
    };
    CHECK(status_of("ai.caliperapp.hello-world") == "READY");

    // The API file token permits only instrument content. The image keeps the
    // framebuffer size (640 x 400 points, one or two pixels per point).
    auto capture = [&](bool instrument) {
        Response r = http(port, "GET", "/v0/capture.png?token=" + token);
        REQUIRE_MESSAGE(r.status == 200, r.body);
        CHECK(r.headers["content-type"] == "image/png");
        int w = 0, h = 0;
        std::vector<uint8_t> px;
        REQUIRE(decode_png(r.body, &w, &h, &px));
        CHECK(((w == 640 && h == 400) || (w == 1280 && h == 800)));
        std::unordered_set<uint32_t> colours;
        for (size_t i = 0; i < (size_t)w * (size_t)h; ++i) {
            uint32_t c;
            std::memcpy(&c, px.data() + 4 * i, 4);
            colours.insert(c);
        }
        if (instrument) {
            CHECK(colours.size() > 1);
            const auto* center = px.data() + 4 * ((h / 2) * w + w / 2);
            CHECK(center[0] == 0);
            CHECK(center[1] == 255);
            CHECK(center[2] == 0);
        } else {
            CHECK(colours.size() == 1);  // Only the background is visible.
        }
        return px;
    };
    const auto landing = capture(false);

#ifdef CALIPER_TESTS_NO_BUILDER
    check_launch_without_commands(http(port, "POST", "/v0/instruments/ai.caliperapp.hello-world/launch", bearer(token)));
    CHECK(status_of("ai.caliperapp.hello-world") == "READY");
#else
    // Launch the hello_world fixture: the window then shows its page.
    Response launched = http(port, "POST", "/v0/instruments/ai.caliperapp.hello-world/launch", bearer(token));
    REQUIRE_MESSAGE(launched.status == 200, launched.body);
    CHECK(parse_json(launched.body).find("id")->as_string() == "ai.caliperapp.hello-world");
    // Waits until `done` holds. The app ending (exit or closed output) ends the wait with a failure.
    auto poll_until = [&](const auto& done) {
        for (;;) {
            if (done()) return true;
            if (p.eof || p.exited()) {
                p.read_some(0);
                REQUIRE_MESSAGE(done(), p.text);
                return true;
            }
            p.read_some(20);
        }
    };
    // Each wait follows a launch, so only PENDING, ACTIVE and CLOSING can still lead to the
    // target. Any other status ends the wait, because the target can then no longer come.
    auto reaches = [&](const std::string& id, const std::string& status, std::string* reason = nullptr) {
        return poll_until([&] {
            const std::string now = status_of(id, reason);
            REQUIRE_MESSAGE((now == status || now == "PENDING" || now == "ACTIVE" || now == "CLOSING"),
                            id << " is " << now);
            return now == status;
        });
    };
    REQUIRE(reaches("ai.caliperapp.hello-world", "ACTIVE"));
#endif

    // The stream's handshake on the protocol's path, with the person's token
    // and with the API file's, which watches it.
    const std::string person = caliper_test::api_token(t.path);
    CHECK(caliper_net::valid_token(person));
    CHECK(person != token);
    std::string role, why;
    REQUIRE_MESSAGE(viewer_handshake("ws://127.0.0.1:" + std::to_string(port) + "/v3/stream?token=" + person, &role, &why),
                    why);
    CHECK(role == CALIPER_NET_ROLE_HUB);
    CHECK_MESSAGE(viewer_handshake("ws://127.0.0.1:" + std::to_string(port) + "/v3/stream?token=" + token, &role, &why),
                  why);

#ifndef CALIPER_TESTS_NO_BUILDER
    // A library fault ends its process. The API reports the fault and accepts a new launch.
    const std::string throwing = "ai.caliperapp.test.throwing";
    const auto launch = [&](const std::string& id) {
        return http(port, "POST", "/v0/instruments/" + id + "/launch", bearer(token));
    };
    const auto first = launch(throwing);
    REQUIRE_MESSAGE(first.status == 200, first.body);
    std::string reason;
    REQUIRE(reaches(throwing, "QUARANTINED", &reason));
    REQUIRE(reason == "crashed in frame(): C++ exception: throwing_instrument.frame");
    // Replace only this app's copy. The rebuilt library keeps the descriptor
    // and draws successfully where the original always throws.
    const auto replacement = fs::path(fixtures) / "replacement";
    fs::copy_file(build_dir / "test-rebuilt" / CALIPER_TEST_THROWING_LIBRARY, replacement);
    fs::rename(replacement, fs::path(fixtures) / CALIPER_TEST_THROWING_LIBRARY);
    const std::string closing = "The previous instrument process is still closing.";
    Response restart;
    const bool finished = poll_until([&] {
        restart = launch(throwing);
        return restart.status != 409 || parse_json(restart.body).find("error")->as_string() != closing;
    });
    REQUIRE_MESSAGE(finished, restart.body);
    REQUIRE_MESSAGE(restart.status == 200, restart.body);
    const Json reply = parse_json(restart.body);
    const Json* status = reply.find("status");
    REQUIRE(status);
    REQUIRE(status->as_string() == "PENDING");
    REQUIRE(reaches(throwing, "ACTIVE"));
    REQUIRE_MESSAGE(p.read_until("The rebuilt instrument drew its first frame."), p.text);
    const auto page = capture(true);
    CHECK(page.size() == landing.size());
    CHECK(page != landing);
#endif

    // SIGTERM closes the hidden window as a click would: the teardown runs, the
    // API file goes, nothing listens, no layout was written.
    const int waits = wait_for_session_end(port, person);
    REQUIRE(p.stop());   // the app still runs when the test stops it
    CHECK_MESSAGE(p.wait() == 0, p.text);
    check_session_end(waits);
    CHECK_FALSE(fs::exists(api_file));
    CHECK_FALSE(fs::exists(fs::path(data) / "imgui.ini"));
    CHECK(open_socket(port) == (int)-1);
    CHECK(p.text.find("the window became visible") == std::string::npos);
    CHECK(p.text.find(person) == std::string::npos);   // never in its standard output or error
}

// A person who asks for the API at a terminal and gives no file for the token
// gets the token and the browser link on the two start lines, and only there.
TEST_CASE("api: the hidden app serves without a token file, and it prints the token that it made on its start lines only") {
    if (!std::getenv("CALIPER_TEST_CALIPER_EXE")) {
        MESSAGE("CALIPER_TEST_CALIPER_EXE is not set: run the ctest entry caliper_cli_app_hidden");
        return;
    }
    const char* exe = caliper_test::app_executable();
    if (!exe) return;
    TempDir t("app-own-token");
    const std::string data = t.str("data");
    fs::create_directories(t.str("user-instruments"));
    Proc p;
    REQUIRE(p.start(exe, {"--hidden", "--api", "--api-port", "0"},
                    {"CALIPER_DATA_DIR=" + data, "CALIPER_USER_INSTRUMENTS_DIR=" + t.str("user-instruments"),
                     "CALIPER_WINDOW_SIZE=640x400"}));
    // A failure message never holds the output of this app, which has tokens.
    const bool served = p.read_until("(agents read ");
    if (!served && !caliper_test::app_renderer_ready(p.text, p.wait())) return;
    REQUIRE(served);
    const std::string api_file = (fs::path(data) / "api.json").string();
    std::ifstream af(api_file);
    const Json api = parse_json(std::string((std::istreambuf_iterator<char>(af)), std::istreambuf_iterator<char>()));
    const std::string first = "[api] Caliper API on " + api.find("url")->as_string() + " with the session token ";
    const size_t at = p.text.find(first);
    REQUIRE(at != std::string::npos);
    const std::string person = p.text.substr(at + first.size(), p.text.find(' ', at + first.size()) - at - first.size());
    CHECK(caliper_net::valid_token(person));
    uint64_t port = 0;
    REQUIRE(api.find("port")->get_u64(&port));
    CHECK(http((uint16_t)port, "GET", "/v0/info", bearer(person)).status == 200);
    std::string viewer;
    if (const Json* link = api.find("blueprint_url")) {
        viewer = link->as_string().substr(link->as_string().find("token=") + 6);
        while (p.text.find("&instrument=<id>\n") == std::string::npos && !p.eof) p.read_some(-1);
        CHECK(p.text.find("[api] Instruments in a browser at " + link->as_string() + "&instrument=<id>\n") != std::string::npos);
    }
    REQUIRE(p.stop());
    CHECK(p.wait() == 0);
    // Each token is there once, and the API file's token for outside agents not at all.
    CHECK(p.text.find(person, at + first.size() + 1) == std::string::npos);
    if (!viewer.empty()) CHECK(p.text.find(viewer, p.text.find(viewer) + 1) == std::string::npos);
    CHECK(p.text.find(api.find("token")->as_string()) == std::string::npos);
}

// A relative --api-token-file names a file in the folder that the command
// started in. The bundled app (Caliper.app, which every macOS build
// assembles) moves into Contents/Resources when GLFW starts
// (GLFW_COCOA_CHDIR_RESOURCES), before Caliper API reads the file, so the
// command line makes the file absolute first.
TEST_CASE("api: the hidden app serves with a relative --api-token-file from another working folder") {
    const char* exe = std::getenv("CALIPER_TEST_CALIPER_EXE");
    if (!exe || !*exe) {
        MESSAGE("CALIPER_TEST_CALIPER_EXE is not set: run the ctest entry caliper_cli_app_hidden");
        return;
    }
    if (!caliper_test::app_executable()) return;
    const fs::path app = api_test::app_executable(exe);
    REQUIRE_MESSAGE(fs::exists(app), app.string());
    TempDir t("app-token-file");
    const std::string data = t.str("data");
    fs::create_directories(t.str("user-instruments"));
    const std::string person = caliper_net::random_token();
    std::ofstream(t.str("api-token")) << person << "\n";
    fs::permissions(t.str("api-token"), fs::perms::owner_read | fs::perms::owner_write);
    // The app starts in the test's folder, the only folder that holds "api-token".
    const fs::path here = fs::current_path();
    fs::current_path(t.path);
    Proc p;
    const bool started =
        p.start(app.string(), {"--hidden", "--api", "--api-port", "0", "--api-token-file", "api-token"},
                {"CALIPER_DATA_DIR=" + data, "CALIPER_USER_INSTRUMENTS_DIR=" + t.str("user-instruments"),
                 "CALIPER_WINDOW_SIZE=640x400"});
    fs::current_path(here);
    REQUIRE(started);
    while (p.text.find("[api] Caliper API on ") == std::string::npos &&
           p.text.find("[api] not started") == std::string::npos && !p.eof && !p.exited()) {
        p.read_some(20);
    }
    if (!caliper_test::app_renderer_ready(p.text, p.eof || p.exited() ? p.wait() : 0)) return;
    REQUIRE_MESSAGE(p.text.find("[api] Caliper API on ") != std::string::npos, p.text);
    // The start line names the file by its absolute path from the starting
    // folder, as the operating system reports that folder.
    const std::string file = (fs::canonical(t.path) / "api-token").lexically_normal().string();
    CHECK_MESSAGE(p.text.find("with the session token from " + file + " (agents read ") != std::string::npos, p.text);
    const std::string api_file = (fs::path(data) / "api.json").string();
    REQUIRE(fs::exists(api_file));
    std::ifstream af(api_file);
    const Json api = parse_json(std::string((std::istreambuf_iterator<char>(af)), std::istreambuf_iterator<char>()));
    uint64_t port64 = 0;
    REQUIRE(api.find("port")->get_u64(&port64));
    const uint16_t port = (uint16_t)port64;
    CHECK(http(port, "GET", "/v0/info", bearer(person)).status == 200);   // the file's token is the session token
    const int waits = wait_for_session_end(port, person);

    REQUIRE(p.stop());   // the app still runs when the test stops it
    CHECK_MESSAGE(p.wait() == 0, p.text);
    check_session_end(waits);   // no instrument process runs, thus the app stops the API directly after the session
    // The complete standard output and error hold no token: not the person's,
    // and not the two of the API file, which the second line names.
    CHECK(p.text.find(person) == std::string::npos);
    CHECK(p.text.find(api.find("token")->as_string()) == std::string::npos);
    if (const Json* link = api.find("blueprint_url")) {
        CHECK(p.text.find("[api] Instruments in a browser: the link is blueprint_url in " + api_file + "\n") != std::string::npos);
        CHECK(p.text.find(link->as_string().substr(link->as_string().find("token=") + 6)) == std::string::npos);
    }
}
