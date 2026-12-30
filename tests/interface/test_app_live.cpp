// The hidden app attaches to the test producer while Caliper API reads
// the catalog, saves instruments and requests renders on the frame thread.
// The driver supplies file drops, workspace transitions and answers to the
// Save prompt. The client checks the document, history and approval results.
#include <doctest/doctest.h>

#include "core/workspace/workspace_files.h"
#include "protocol/env_gen.h"
#include "protocol/net/sha1.h"
#include "../support/api_start.h"
#include "../support/app_renderer.h"
#include "../support/net_hub.h"
#include "../support/platform/test_proc_posix.h"
#include "../support/test_temp.h"
#include "../support/mcp_connection.h"
#include "../support/test_wait.h"

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& name) : path(caliper_test::unique_temp_path("caliper-live-" + name)) {
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string str(const std::string& sub) const { return (path / sub).string(); }
};

struct Http {
    int status = 0;
    std::string body;
};

// One request to 127.0.0.1:<port> on a connection of its own.
Http http(uint16_t port, const std::string& method, const std::string& target, const std::string& token,
          const std::string& body = {}) {
    Http out;
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    REQUIRE(fd >= 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    REQUIRE(::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
    std::string req = method + " " + target + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
                      "\r\nAuthorization: Bearer " + token + "\r\nConnection: close\r\n";
    if (method == "POST")
        req += "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
    req += "\r\n" + body;
    for (size_t sent = 0; sent < req.size();) {
        const ssize_t n = ::send(fd, req.data() + sent, req.size() - sent, 0);
        REQUIRE(n > 0);
        sent += (size_t)n;
    }
    std::string raw;
    char buf[65536];
    for (;;) {
        const ssize_t n = ::recv(fd, buf, sizeof buf, 0);
        if (n <= 0) break;
        raw.append(buf, (size_t)n);
    }
    ::close(fd);
    const size_t head_end = raw.find("\r\n\r\n");
    REQUIRE_MESSAGE(head_end != std::string::npos, raw);
    out.status = std::atoi(raw.c_str() + raw.find(' ') + 1);
    out.body = raw.substr(head_end + 4);
    return out;
}

json command(uint16_t port, const std::string& token, const std::string& name, const json& args = json::object()) {
    const Http r = http(port, "POST", "/v0/commands/" + name, token, args.dump());
    REQUIRE_MESSAGE(r.status == 200, name << ": " << r.status << " " << r.body);
    const json env = json::parse(r.body, nullptr, false);
    REQUIRE(env.is_object());
    return env;
}

json ok(uint16_t port, const std::string& token, const std::string& name, const json& args = json::object()) {
    json env = command(port, token, name, args);
    caliper_test::follow_command_job(env, [&](const json& query) {
        return command(port, token, "events.wait", query).at("result");
    });
    REQUIRE_MESSAGE(env["ok"] == true, name << ": " << env.dump());
    return env.at("result");
}

// The capture and render commands return a PNG that a client can open. The result has its RGBA pixels, one row after the other.
std::vector<std::uint32_t> check_png(const json& result) {
    std::string png;
    REQUIRE(caliper_net::base64_decode(result.at("png_base64").get<std::string>(), &png));
    int width, height, channels;
    auto* pixels = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(png.data()),
                                        static_cast<int>(png.size()), &width, &height, &channels, 4);
    REQUIRE(pixels);
    std::vector<std::uint32_t> out(std::size_t(width) * height);
    std::memcpy(out.data(), pixels, out.size() * 4);
    stbi_image_free(pixels);
    CHECK(result.at("width") == width);
    CHECK(result.at("height") == height);
    return out;
}

// The live entries of the catalog, by id.
std::map<std::string, json> live_entries(uint16_t port, const std::string& token) {
    const json listed = ok(port, token, "catalog.list", {{"kind", "live"}});
    std::map<std::string, json> out;
    for (const json& e : listed["entries"]) out[e["id"].get<std::string>()] = e;
    return out;
}

// ---- the hidden app driven by CALIPER_TEST_BLUEPRINT_UI, beside a producer ----

struct Env {
    std::string exe, producer, instruments;
    std::string window;
    bool ok = false;
};

Env test_env() {
    Env e;
    const char* exe = caliper_test::app_executable();
    const char* producer = std::getenv(caliper_env::kTestProducerExe);
    const char* instruments = std::getenv(caliper_env::kTestInstruments);
    if (!exe || !producer || !*producer || !instruments || !*instruments) return e;
    e.exe = exe;
    e.producer = producer;
    e.instruments = instruments;
    if (const char* w = std::getenv(caliper_env::kTestWindow); w && *w) e.window = w;
    e.ok = true;
    return e;
}

// A producer: its hub's stream link (with its token) once it listens.
// `stream_dir`, when not empty, is where it writes its stream file.
std::string start_producer(Proc& p, const Env& env, const std::string& stream_dir = {},
                           std::vector<std::string> args = {}, const std::optional<std::string>& input = {}) {
    // Use the producer's default tensor dimensions, also checked in the live catalog.
    if (!stream_dir.empty()) {
        args.push_back("--stream-file");
        args.push_back(stream_dir);
    }
    REQUIRE(p.start(env.producer, args, {}, input));
    REQUIRE_MESSAGE(p.read_until("[producer] hub "), p.text);
    REQUIRE(p.read_until("\n"));
    const size_t at = p.text.find("[producer] hub ") + std::string("[producer] hub ").size();
    return p.text.substr(at, p.text.find('\n', at) - at);
}

// Waits for the exit of an app that its UI script quits, and returns the exit code. A stopped
// script leaves the app running, thus the stop is a failure and the app gets SIGTERM.
int script_exit(Proc& app) {
    const auto stopped = [&] { return app.text.find("[ui] stopped") != std::string::npos; };
    while (!stopped() && !app.eof && !app.exited()) app.read_some(20);
    CHECK_MESSAGE(!stopped(), app.text);
    if (stopped()) app.stop();
    return app.wait();
}

// The input script's end: "[ui] done" or "[ui] stopped: ...". False when the app ended first.
bool script_ended(Proc& app) {
    const auto ended = [&] {
        return app.text.find("[ui] done") != std::string::npos || app.text.find("[ui] stopped") != std::string::npos;
    };
    for (;;) {
        if (ended()) return true;
        if (app.eof || app.exited()) {
            app.read_some(0);
            return ended();
        }
        app.read_some(20);
    }
}

template <typename F>
bool eventually(Proc& app, F pred);

// The app omits the query. Omit the address too, but keep the reported name or PID and the rest of the line.
std::string app_output(const Proc& app) {
    std::string text = app.text;
    for (auto at = text.find("://"); at != std::string::npos; at = text.find("://", at)) {
        const auto start = text.find_last_of(" \t\r\n", at);
        const auto end = text.find_first_of(" \t\r\n", at);
        at = start == std::string::npos ? 0 : start + 1;
        text.replace(at, end - at, "[address]");
    }
    return text;
}

// Waits until the app's output holds `needle`, reading as it goes. False when the app ended or its
// input script stopped first.
bool app_says(Proc& app, const std::string& needle) {
    if (eventually(app, [&] { return app.text.find(needle) != std::string::npos; })) return true;
    MESSAGE(app_output(app));
    return false;
}

std::vector<std::string> app_env(const Env& env, const TempDir& t, const std::string& script = {}) {
    return {std::string(caliper_env::kDataDir) + "=" + t.str("data"),
            std::string(caliper_env::kUserInstrumentsDir) + "=" + t.str("user-instruments"),
            std::string(caliper_env::kWindowSize) + "=" + (env.window.empty() ? std::string("800x500") : env.window),
            std::string(caliper_env::kTestBlueprintUi) + "=" + script};
}

// Wait for the complete startup line of the backend that the app links.
bool renderer_ready(Proc& app) {
    const bool started = app.read_until("[renderer] " CALIPER_TEST_RENDERER "\n");
    return caliper_test::app_renderer_ready(app.text, started ? 0 : app.wait());
}

// Waits until `pred` holds, reading the app's output meanwhile. False when the app ended or its
// input script stopped first: a stopped script leaves the app running, and the state that its
// later steps make can then no longer come. The app writes in order, thus what the script made
// before its stop is already read.
template <typename F>
bool eventually(Proc& app, F pred) {
    for (;;) {
        if (pred()) return true;
        if (app.eof || app.exited() || app.text.find("[ui] stopped") != std::string::npos) {
            app.read_some(0);
            return pred();
        }
        app.read_some(50);
    }
}

// Waits until the entropy source has an update time other than `before`, and returns that time.
// The catalog holds null until the first value arrives. Returns `before` when the app ended first.
std::string next_update(Proc& app, uint16_t port, const std::string& token, const std::string& before) {
    std::string at;
    const bool changed = eventually(app, [&] {
        const auto live = live_entries(port, token);
        if (!live.count("live:attn.entropy")) return false;
        const json& updated = live.at("live:attn.entropy").at("updated_at");
        if (updated.is_null()) return false;
        at = updated.get<std::string>();
        return at != before;
    });
    return changed ? at : before;
}

// The input script's "[ui] stopped: <why>" line, or "" while it has not stopped.
std::string script_stop(const Proc& app) {
    const size_t at = app.text.find("[ui] stopped");
    return at == std::string::npos ? std::string() : app.text.substr(at, app.text.find('\n', at) - at);
}

// Waits until the input script touches `file`. A script that stopped touches no more files, so the
// wait then fails at once with the script's reason.
void script_touches(Proc& app, const std::string& file) {
    std::string stop;
    const bool touched =
        eventually(app, [&] { return fs::exists(file) || !(stop = script_stop(app)).empty(); }) && fs::exists(file);
    const std::string why = stop.empty() ? "the app ended before the input script touched " + file
                                         : "the input script stopped before it touched " + file + ": " + stop;
    REQUIRE_MESSAGE(touched, why << "\n" << app.text);
}

}  // namespace

TEST_CASE("app live: F4 lists a caliper.serve() stream from its stream file, Enter attaches it without its link, and F5 shows it again") {
    const Env env = test_env();
    if (!env.ok) {
        MESSAGE(caliper_env::kTestCaliperExe << ", " << caliper_env::kTestProducerExe << " or "
                << caliper_env::kTestInstruments << " is not set: run the ctest entry caliper_app_live_f4_stream");
        return;
    }
    TempDir t("f4");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    Proc producer;
    const std::string link = start_producer(producer, env, t.str("data"));
    const std::string key = "token=";
    const auto at = link.find(key);
    REQUIRE(at != std::string::npos);
    const auto token = link.substr(at + key.size());
    REQUIRE_FALSE(token.empty());
    Proc app;
    REQUIRE(app.start(env.exe, {"--hidden", "--instruments", env.instruments, "--workspace", t.str("ws")},
                      app_env(env, t, "patience event;page landing;key f4;item session:attach present;"
                                      "key enter;page live;press page:home;page landing;key f5;page live;quit")));
    if (!renderer_ready(app)) {
        app.stop();
        app.wait();
        return;
    }
    REQUIRE_MESSAGE(script_ended(app), app.text);
    REQUIRE_MESSAGE(app.text.find("[ui] done") != std::string::npos, app.text);   // a stopped script leaves the app running
    CHECK(app.text.find("[live] attached: attention_train.py") != std::string::npos);
    CHECK_MESSAGE(app.wait() == 0, app.text);
    // The listing gave no more than the link: the token never shows in what the
    // app writes (its Activity and stderr name the stream without it).
    CHECK(app.text.find(token) == std::string::npos);
    // The producer removes its stream file when it stops.
    const std::string stream_file = t.str("data/streams/" + std::to_string(producer.pid) + ".json");
    CHECK(fs::exists(stream_file));
    producer.stop();
    CHECK(producer.wait() == 0);
    CHECK_FALSE(fs::exists(stream_file));
}

TEST_CASE("app live: the stream stays attached across Home and the blueprint page until Detach, and a blueprint over live "
          "sources keeps its data after Home and back") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("home");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    Proc producer;
    const std::string link = start_producer(producer, env);
    const std::string script =
        "patience event;page live;item live:state present;press page:home;page landing;touch " + t.str("home") +
        ";wait-file " + t.str("blueprint-ready") + ";page blueprint;press page:home;page landing;touch " +
        t.str("home2") + ";wait-file " + t.str("back") +
        ";page blueprint;press page:home;page landing;press command:live;page live;press page:detach;page landing;touch " +
        t.str("detached");
    Proc app;
    REQUIRE(app.start(env.exe,
                      caliper_test::with_api(t.path, {"--hidden", "--instruments", env.instruments, "--url", "-",
                                                      "--workspace", t.str("ws")}),
                      app_env(env, t, script), link + "\n"));
    if (!renderer_ready(app)) {
        app.stop();
        app.wait();
        return;
    }
    REQUIRE_MESSAGE(app.read_until("[api] Instruments in a browser"), app.text);
    const json api = json::parse(std::ifstream(t.str("data") + "/api.json"), nullptr, false);
    REQUIRE(api.is_object());
    const uint16_t port = api["port"].get<uint16_t>();
    const std::string token = caliper_test::api_token(t.path);
    REQUIRE(token.size() >= 22);

    // Home from the live page: the stream stays attached, and its sources stay
    // in the catalog and keep arriving on the landing screen.
    script_touches(app, t.str("home"));
    const std::string updated = next_update(app, port, token, "");
    REQUIRE_FALSE(updated.empty());
    CHECK(next_update(app, port, token, updated) != updated);
    CHECK(app.text.find("[live] detached") == std::string::npos);

    // A blueprint over a live source, opened on the blueprint page, then Home and back:
    // its panel follows the stream both times.
    ok(port, token, "blueprint.new", {{"title", "Entropy"}});
    ok(port, token, "source.add", {{"id", "entropy"}, {"catalog", "live:attn.entropy"}});
    ok(port, token, "panel.create",
       {{"id", "heads"}, {"primitive", "heatmap"}, {"title", "Entropy by layer and head"}, {"bind", {{"values", "entropy"}}}});
    ok(port, token, "instrument.save");
    CHECK(ok(port, token, "instrument.open", {{"id", "entropy"}})["title"] == "Entropy");
    auto heads = [&] { return ok(port, token, "panel.data", {{"panel", "heads"}}); };
    REQUIRE(eventually(app, [&] { return heads()["data"].is_object(); }));
    std::ofstream(t.str("blueprint-ready")).put('\n');
    script_touches(app, t.str("home2"));
    CHECK(app.text.find("[live] detached") == std::string::npos);
    CHECK(live_entries(port, token).count("live:attn.entropy") == 1);
    CHECK(ok(port, token, "instrument.open", {{"id", "entropy"}})["title"] == "Entropy");
    REQUIRE(eventually(app, [&] { return heads()["data"].is_object(); }));

    // Detach removes the live source from the catalog and the saved panel.
    std::ofstream(t.str("back")).put('\n');
    script_touches(app, t.str("detached"));
    CHECK(app_says(app, "[live] detached: attention_train.py"));
    CHECK(eventually(app, [&] { return live_entries(port, token).empty(); }));
    CHECK(ok(port, token, "instrument.open", {{"id", "entropy"}})["title"] == "Entropy");
    CHECK(heads()["data"].is_null());
    REQUIRE(script_ended(app));
    CHECK_MESSAGE(app.text.find("[ui] done") != std::string::npos, app.text);
    app.stop();
    CHECK_MESSAGE(app.wait() == 0, app.text);
    producer.stop();
    CHECK(producer.wait() == 0);
}

TEST_CASE("app live: the stream stays attached while a second request waits and Detach cancels both") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("detach-pending");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    Proc first, second;
    const std::string link = start_producer(first, env);
    // Only the second stream has a row in Sessions. Enter queues its URL while
    // the workspace is busy. The Live command returns to the first stream for Detach.
    start_producer(second, env, t.str("data"));
    REQUIRE(fs::exists(t.str("data/streams/" + std::to_string(second.pid) + ".json")));
    const std::string script =
        "patience event;page live;wait-file " + t.str("held") +
        ";press page:home;page landing;press section:sessions;item session:attach present;worker busy;key enter;page landing;"
        "press command:live;page live;worker busy;press page:detach;page landing;worker busy;touch " + t.str("detached") +
        ";worker idle;page landing;touch " + t.str("idle");
    Proc app;
    REQUIRE(app.start(env.exe,
                      caliper_test::with_api(t.path, {"--hidden", "--instruments", env.instruments, "--url", "-",
                                                      "--workspace", t.str("ws")}),
                      app_env(env, t, script), link + "\n"));
    REQUIRE(renderer_ready(app));
    REQUIRE_MESSAGE(app.read_until("[api] Instruments in a browser"), app.text);
    constexpr char attached_prefix[] = "[live] attached: ";
    const auto unexpected_attach = [&] {
        const auto first_event = app.text.find(attached_prefix);
        return app.text.find("[live] attach failed:") != std::string::npos ||
               (first_event != std::string::npos &&
                app.text.find(attached_prefix, first_event + sizeof attached_prefix - 1) != std::string::npos);
    };
    const auto wait_for_step = [&](auto ready) {
        const bool reached = eventually(app, [&] { return unexpected_attach() || ready(); });
        REQUIRE_MESSAGE(!unexpected_attach(), "Unexpected live attachment or refusal\n" << app.text);
        REQUIRE_MESSAGE(script_stop(app).empty(), app.text);
        return reached;
    };
    const bool live_ready = wait_for_step([&] { return app.text.find("[ui] page live\n") != std::string::npos; });
    REQUIRE_MESSAGE(live_ready, app.text);
    const uint16_t port = json::parse(std::ifstream(t.str("data/api.json")), nullptr, false)["port"].get<uint16_t>();
    const auto token = caliper_test::api_token(t.path);
    // The attach log can still show the endpoint and pid zero. The catalog identifies the producer.
    const std::string first_session = "attention-" + std::to_string(first.pid);
    const bool first_session_ready = wait_for_step([&] {
        const auto live = live_entries(port, token);
        const auto entry = live.find("live:attn.entropy");
        return entry != live.end() && entry->second["origin"].value("session", std::string()) == first_session;
    });
    REQUIRE_MESSAGE(first_session_ready, app.text);
    // The app reads the list of instruments when the project opens. A new blueprint makes that list old, and the
    // visit of Home then reads it again. Hold that scan until the app cancels the queued URL on Detach.
    ok(port, token, "blueprint.new", {{"title", "Entropy"}});
    {
        std::error_code ec;
        caliper_workspace::WorkspaceLock edit(t.str("ws"), ec);
        REQUIRE_MESSAGE(!ec, ec.message());
        REQUIRE(std::ofstream(t.str("held")).good());
        const bool reached_detach = wait_for_step([&] { return fs::exists(t.str("detached")); });
        REQUIRE_MESSAGE(reached_detach, "The app exited before the Detach marker\n" << app.text);
    }
    // A surviving request can open Live before the script confirms Landing.
    const bool finished = wait_for_step([&] { return app.text.find("[ui] done\n") != std::string::npos; });
    REQUIRE_MESSAGE((finished && !app.eof && !app.exited()), "The app exited before the idle check\n" << app.text);
    REQUIRE_MESSAGE(fs::exists(t.str("idle")), "The script completed without the idle and Landing marker\n" << app.text);
    CHECK(live_entries(port, token).empty());
    // The script has finished, so missing evidence fails here. The initial URL
    // can also defer during startup. Require the deferral after Enter and before Live Page.
    const auto attached = app.text.find(attached_prefix);
    REQUIRE_MESSAGE(attached != std::string::npos, app.text);
    const auto label = attached + sizeof attached_prefix - 1;
    const auto label_end = app.text.find('\n', label);
    REQUIRE_MESSAGE(label_end != std::string::npos, app.text);
    const std::string first_detach = "[live] detached: " + app.text.substr(label, label_end - label) + '\n';
    const auto enter = app.text.find("[ui] pressed enter\n", attached);
    const auto deferred = app.text.find("[live] stream request deferred\n", enter);
    const auto live_page = app.text.find("[ui] pressed command:live\n", enter);
    const auto detached = app.text.find(first_detach, attached);
    CHECK_MESSAGE((attached < enter && enter < deferred && deferred < live_page && live_page < detached &&
                   detached != std::string::npos),
                  "Expected first attach, Enter, stream deferral, Live Page and first detach in order");
    REQUIRE_MESSAGE(app.stop(), "The app exited before test shutdown\n" << app.text);
    CHECK_MESSAGE(app.wait() == 0, app.text);
    CHECK_MESSAGE(!unexpected_attach(), "Unexpected live attachment or refusal\n" << app.text);
    for (Proc* producer : {&first, &second}) {
        producer->stop();
        CHECK(producer->wait() == 0);
    }
}

TEST_CASE("app live: a second stream replaces the first; a stream that ends while the person is elsewhere keeps its "
          "last data; quitting while attached detaches") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("second");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    std::optional<hub_test::HubRunner> hub;
    Proc first;
    std::string link;
    SUBCASE("the producer starts its own hub") { link = start_producer(first, env); }
    SUBCASE("the producer joins the empty hub after the app returns Home") { link = hub.emplace().url(); }
    const std::string script = "patience event;page live;press page:home;page landing;wait-file " + t.str("second-ready") +
                               ";press section:sessions;item session:attach present;key enter;page live;"
                               "press page:home;page landing;touch " +
                               t.str("home");
    Proc app;
    REQUIRE(app.start(env.exe,
                      caliper_test::with_api(t.path, {"--hidden", "--instruments", env.instruments, "--url", "-",
                                                      "--workspace", t.str("ws")}),
                      app_env(env, t, script), link + "\n"));
    if (!renderer_ready(app)) {
        app.stop();
        app.wait();
        return;
    }
    REQUIRE_MESSAGE(app.read_until("[api] Instruments in a browser"), app.text);
    const json api = json::parse(std::ifstream(t.str("data") + "/api.json"), nullptr, false);
    REQUIRE(api.is_object());
    const uint16_t port = api["port"].get<uint16_t>();
    const std::string token = caliper_test::api_token(t.path);
    REQUIRE(token.size() >= 22);
    if (hub) {
        // Live confirms that the app accepted the empty hub. The next draw confirms Home.
        const auto home = [&] { return app.text.find("[ui] page landing\n") != std::string::npos; };
        const bool reached = eventually(app, [&] {
            return home() || app.text.find("[live] attach failed:") != std::string::npos;
        });
        REQUIRE_MESSAGE((reached && home()), app_output(app));
        const auto live = app.text.find("[ui] page live\n");
        REQUIRE_MESSAGE(live != std::string::npos, app_output(app));
        CHECK_MESSAGE(app.text.find("[live] stream request deferred\n") < live, app_output(app));
        start_producer(first, env, {}, {"--hub", "-"}, link + "\n");
    }
    // Each request has one answer. Wait for the complete line even if the pipe splits it.
    const auto require_attachment = [&](pid_t pid, size_t from) {
        const auto answer = [&] {
            return std::min({app.text.find("[live] attached:", from), app.text.find("[live] attach failed:", from),
                             app.text.find("[live] session ended:", from), app.text.find("[live] session lost:", from)});
        };
        const bool complete = eventually(app, [&] { return app.text.find('\n', answer()) != std::string::npos; });
        const std::string expected = "[live] attached: attention_train.py (pid " + std::to_string(pid) + ")\n";
        REQUIRE_MESSAGE((complete && app.text.compare(answer(), expected.size(), expected) == 0),
                        "Expected " << expected << app_output(app));
    };
    require_attachment(first.pid, 0);

    // Only the second producer writes a stream file. Sessions lists it,
    // and Enter replaces the first stream with the selected second stream.
    Proc second;
    start_producer(second, env, t.str("data"));
    const pid_t second_pid = second.pid;   // Proc::wait() forgets it
    const auto before_second = app.text.size();
    std::ofstream(t.str("second-ready")).put('\n');
    require_attachment(second_pid, before_second);
    CHECK(app.text.find("[live] detached: attention_train.py (pid " + std::to_string(first.pid) + ")") !=
          std::string::npos);
    const std::string session = "attention-" + std::to_string(second_pid);
    CHECK(eventually(app, [&] {
        const auto live = live_entries(port, token);
        return live.count("live:attn") && live.at("live:attn")["origin"].value("session", std::string()) == session;
    }));

    // The second stream ends while the landing shows: the session ended, its
    // sources keep their last data, and nothing detaches.
    script_touches(app, t.str("home"));
    second.stop();
    CHECK(second.wait() == 0);
    REQUIRE_MESSAGE(app_says(app, "[live] session ended: attention_train.py"), app.text);
    const auto retained = live_entries(port, token);
    REQUIRE(retained.count("live:attn") == 1);
    CHECK(retained.at("live:attn")["origin"]["session"] == session);
    const size_t ended_at = app.text.find("[live] session ended");
    CHECK(app.text.find("[live] detached: attention_train.py (pid " + std::to_string(second_pid) + ")") ==
          std::string::npos);

    // Quitting while attached detaches on the way out and exits cleanly.
    app.stop();
    CHECK_MESSAGE(app.wait() == 0, app.text);
    CHECK_MESSAGE(app.text.find("[live] detached: attention_train.py (pid " + std::to_string(second_pid) + ")",
                                ended_at) != std::string::npos,
                  app.text.substr(ended_at == std::string::npos ? 0 : ended_at));
    first.stop();
    CHECK(first.wait() == 0);
}

TEST_CASE("app live: a second session of the same hub is a run of its own, and it starts without the kept steps of the "
          "first") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("hub-sessions");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    // The steps of the first session start at 1. Those of the second session start far above every step that the first
    // one reaches here, thus a lower step in the second run is a step of the first session.
    constexpr std::int64_t second_start = 1'000'000;
    Proc first, second;
    const std::string hub = start_producer(first, env, {}, {"--first-step", "1"});
    const std::string link =
        start_producer(second, env, {}, {"--hub", "-", "--first-step", std::to_string(second_start)}, hub + "\n");
    const auto session = [](const Proc& p) { return "attention-" + std::to_string(p.pid); };
    // The person enters the link of the second session on the page of the sessions.
    const std::string script = "patience event;wait-file " + t.str("ready") +
                               ";press page:home;page landing;press section:sessions;press session:link;type " + link + ";key enter";
    Proc app;
    REQUIRE(app.start(env.exe,
                      caliper_test::with_api(t.path, {"--hidden", "--instruments", env.instruments, "--url", "-",
                                                      "--workspace", t.str("ws")}),
                      app_env(env, t, script), hub + "&session=" + session(first) + "\n"));
    if (!renderer_ready(app)) {
        app.stop();
        app.wait();
        return;
    }
    REQUIRE_MESSAGE(app.read_until("[api] Instruments in a browser"), app.text);
    const uint16_t port = json::parse(std::ifstream(t.str("data/api.json")), nullptr, false)["port"].get<uint16_t>();
    const std::string token = caliper_test::api_token(t.path);
    ok(port, token, "blueprint.new", {{"title", "Two Streams"}});
    ok(port, token, "source.add", {{"id", "entropy"}, {"catalog", "live:attn.entropy"}, {"history", 65536}});
    ok(port, token, "panel.create", {{"id", "heads"}, {"primitive", "heatmap"}, {"bind", {{"values", "entropy"}}}});
    ok(port, token, "instrument.save");
    // The kept steps of the source once its last one is at least `step`.
    json kept;
    const auto keeps = [&](std::int64_t step) {
        return eventually(app, [&] {
            const json cursor = ok(port, token, "cursor.get");
            for (const auto& source : cursor["sources"])
                if (source["id"] == "entropy") kept = source;
            return kept.is_object() && kept["last"].get<std::int64_t>() >= step;
        });
    };
    REQUIRE_MESSAGE(keeps(1), app.text);
    CHECK(kept["last"].get<std::int64_t>() < second_start);

    REQUIRE(std::ofstream(t.str("ready")).good());
    REQUIRE_MESSAGE(keeps(second_start), app.text);
    CHECK(live_entries(port, token).at("live:attn")["origin"]["session"] == session(second));
    CHECK_MESSAGE(kept["first"].get<std::int64_t>() >= second_start, kept.dump());

    app.stop();
    CHECK_MESSAGE(app.wait() == 0, app.text);
    for (Proc* producer : {&second, &first}) {
        producer->stop();
        CHECK(producer->wait() == 0);
    }
}

TEST_CASE("app live: a second attach that fails leaves the attached stream attached") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("restore");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    Proc producer, second;
    const std::string link = start_producer(producer, env);
    // Discovery lists a nonempty token. A short token fails validation during
    // attach, before a slow connection can leave the second stream pending.
    const auto other = start_producer(second, env, t.str("data"));
    const auto file = t.str("data/streams/" + std::to_string(second.pid) + ".json");
    auto row = json::parse(std::ifstream(file));
    row["stream_url"] = other.substr(0, other.find('?')) + "?token=short";
    REQUIRE((std::ofstream(file) << row).good());
    const std::string script = "patience event;page live;press page:home;page landing;wait-file " + t.str("ready") +
                               ";press section:sessions;worker idle;press session:attach";
    Proc app;
    REQUIRE(app.start(env.exe,
                      caliper_test::with_api(t.path, {"--hidden", "--instruments", env.instruments, "--url", "-",
                                                      "--workspace", t.str("ws")}),
                      app_env(env, t, script), link + "\n"));
    if (!renderer_ready(app)) {
        app.stop();
        app.wait();
        return;
    }
    REQUIRE_MESSAGE(app.read_until("[api] Instruments in a browser"), app.text);
    const uint16_t port = json::parse(std::ifstream(t.str("data") + "/api.json"), nullptr, false)["port"].get<uint16_t>();
    const std::string token = caliper_test::api_token(t.path);
    const auto original = "attention-" + std::to_string(producer.pid);
    const auto first_attached = [&] {
        const auto live = live_entries(port, token);
        return live.count("live:attn") && live.at("live:attn")["origin"]["session"] == original;
    };
    REQUIRE(eventually(app, first_attached));
    REQUIRE(std::ofstream(t.str("ready")).good());
    // The idle worker lets the app process Attach in the frame that consumes the press.
    REQUIRE(script_ended(app));
    REQUIRE_MESSAGE(app.text.find("[ui] done") != std::string::npos, app.text);
    REQUIRE_MESSAGE(app.text.find("[live] attach failed:") != std::string::npos, app.text);
    CHECK(eventually(app, first_attached));
    app.stop();
    CHECK_MESSAGE(app.wait() == 0, app.text);
    second.stop();
    CHECK(second.wait() == 0);
    producer.stop();
    CHECK(producer.wait() == 0);
}

TEST_CASE("app live: files dropped on the live page start a new blueprint beside the live sources, or go into an open "
          "blueprint with unsaved changes") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("drop");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    for (const char* name : {"runs_a", "runs_b", "runs_c"}) {
        std::ofstream f(t.str(std::string(name) + ".csv"));
        f << "step,loss\n";
        for (int i = 0; i < 20; ++i) f << i << "," << 1.0 / (i + 1) << "\n";
    }
    Proc producer;
    const std::string link = start_producer(producer, env);
    // A drop on the live page; then, with the new blueprint unsaved, a second drop
    // from the live page goes into it; saved, a third drop starts another.
    const std::string script =
        "patience event;page live;drop " + t.str("runs_a.csv") +
        ";page blueprint;pane source table:runs_a;touch " + t.str("first") + ";wait-file " + t.str("next") +
        ";press page:home;page landing;press command:live;page live;drop " +
        t.str("runs_b.csv") + ";page blueprint;pane source table:runs_b;touch " + t.str("second") + ";wait-file " +
        t.str("saved") + ";press page:home;page landing;press command:live;page live;drop " + t.str("runs_c.csv") +
        ";page blueprint;pane source table:runs_c;touch " + t.str("third");
    Proc app;
    REQUIRE(app.start(env.exe,
                      caliper_test::with_api(t.path, {"--hidden", "--instruments", env.instruments, "--url", "-",
                                                      "--workspace", t.str("ws")}),
                      app_env(env, t, script), link + "\n"));
    if (!renderer_ready(app)) {
        app.stop();
        app.wait();
        return;
    }
    REQUIRE_MESSAGE(app.read_until("[api] Instruments in a browser"), app.text);
    const json api = json::parse(std::ifstream(t.str("data") + "/api.json"), nullptr, false);
    REQUIRE(api.is_object());
    const uint16_t port = api["port"].get<uint16_t>();
    const std::string token = caliper_test::api_token(t.path);
    REQUIRE(token.size() >= 22);

    script_touches(app, t.str("first"));
    REQUIRE(eventually(app, [&] { return live_entries(port, token).count("live:attn.entropy") == 1; }));
    auto new_count = [&] {
        size_t n = 0;
        const json hist = ok(port, token, "history.list");
        for (const auto& step : hist["undo"])
            if (step.value("label", std::string()) == "blueprint.new") ++n;
        return n;
    };
    const json first = ok(port, token, "blueprint.get");
    CHECK(first["id"].is_null());
    CHECK(first["dirty"] == true);
    const size_t news_first = new_count();
    CHECK(news_first >= 1);
    std::ofstream(t.str("next")).put('\n');
    script_touches(app, t.str("second"));
    const json second = ok(port, token, "blueprint.get");
    CHECK(second["id"].is_null());
    CHECK(second["dirty"] == true);
    CHECK(new_count() == news_first);   // the same, unsaved blueprint
    const json saved = ok(port, token, "instrument.save");
    const std::string saved_id = saved["id"].get<std::string>();
    CHECK(ok(port, token, "blueprint.get")["id"] == saved_id);
    std::ofstream(t.str("saved")).put('\n');
    script_touches(app, t.str("third"));
    const json third = ok(port, token, "blueprint.get");
    CHECK(third["id"].is_null());   // a new blueprint this time
    CHECK(third["id"] != saved_id);
    CHECK(third["dirty"] == true);
    CHECK(new_count() == news_first + 1);
    REQUIRE(script_ended(app));
    CHECK_MESSAGE(app.text.find("[ui] done") != std::string::npos, app.text);
    CHECK(app.text.find("[live] detached") == std::string::npos);
    app.stop();
    CHECK_MESSAGE(app.wait() == 0, app.text);
    producer.stop();
    CHECK(producer.wait() == 0);
}

// ---- "Save changes to <name>?" (src/app/builder/save_prompt.h) ----

namespace {

// The hidden app on an empty workspace with Caliper API, and its API port and
// the person's token; false when it runs without Metal (skipped).
struct SaveApp {
    Proc app;
    uint16_t port = 0;
    std::string token;
    bool start(const Env& env, const TempDir& t, const std::string& script = {}) {
        REQUIRE(app.start(env.exe, caliper_test::with_api(t.path, {"--hidden", "--instruments", env.instruments, "--workspace", t.str("ws")}),
                          app_env(env, t, script)));
        if (!renderer_ready(app)) {
            app.stop();
            app.wait();
            return false;
        }
        REQUIRE_MESSAGE(app.read_until("[api] Instruments in a browser"), app.text);
        const json api = json::parse(std::ifstream(t.str("data") + "/api.json"), nullptr, false);
        REQUIRE(api.is_object());
        port = api["port"].get<uint16_t>();
        token = caliper_test::api_token(t.path);
        REQUIRE(token.size() >= 22);
        return true;
    }
    json blueprint() { return ok(port, token, "blueprint.get"); }
    void reach(const TempDir& t, const std::string& file) {
        script_touches(app, t.str(file));
    }
    size_t count(const std::string& needle) const {
        size_t n = 0;
        for (size_t at = app.text.find(needle); at != std::string::npos; at = app.text.find(needle, at + 1)) ++n;
        return n;
    }
};

void go_on(const TempDir& t, const std::string& file) { std::ofstream(t.str(file)).put('\n'); }

// The open blueprint's text with its title changed, as an edit that leaves it unsaved.
void retitle(SaveApp& a, const std::string& from, const std::string& to) {
    std::string text = a.blueprint()["text"].get<std::string>();
    const std::string old_line = "title = \"" + from + "\"";
    const size_t at = text.find(old_line);
    REQUIRE_MESSAGE(at != std::string::npos, text);
    text.replace(at, old_line.size(), "title = \"" + to + "\"");
    ok(a.port, a.token, "blueprint.set_text", {{"text", text}});
}

// Open the project before the page can create a draft.
const std::string kNewDraft =
    "patience event;page landing;setup dismiss;landing section projects;worker idle;"
    "key enter;page blueprint;press page:new-instrument;item canvas present;";

}  // namespace

TEST_CASE("app save: F3 New Instrument over unsaved changes asks Save changes first; Cancel keeps the blueprint, "
          "Don't Save and Save go on") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("save-new");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    auto title = [&](SaveApp& app) { return app.blueprint()["json"]["instrument"]["title"]; };
    const std::string script = kNewDraft + "wait-file " + t.str("first") +
        ";key f3;save until;touch " + t.str("asked") + ";wait-file " + t.str("cancel") +
        ";save cancel;wait-file " + t.str("discard") + ";key f3;save dont-save;wait-file " + t.str("save") +
        ";key f3;save save;dialog Save Instrument;key cmd+a;type Beta;key enter";
    SaveApp a;
    if (!a.start(env, t, script)) return;

    CHECK(eventually(a.app, [&] { return title(a) == "Untitled"; }));
    // The first instrument gets a panel that a new one lacks, so the test tells
    // the two apart after Cancel and after Don't Save.
    ok(a.port, a.token, "panel.create",
       {{"id", "first"}, {"primitive", "text"}, {"options", {{"text", "the first instrument"}}}});
    auto first = [&] { return a.blueprint()["json"].dump().find("the first instrument") != std::string::npos; };
    go_on(t, "first");
    CHECK(first());
    CHECK(a.blueprint()["id"].is_null());
    CHECK(a.blueprint()["dirty"] == true);   // a new instrument has no file yet
    // F3 again: the question holds the new blueprint back.
    a.reach(t, "asked");
    CHECK(a.blueprint()["id"].is_null());
    CHECK(title(a) == "Untitled");
    CHECK(app_says(a.app, "[save] Save changes to Untitled? waiting"));
    // Cancel: nothing changed.
    go_on(t, "cancel");
    CHECK(app_says(a.app, "[save] Cancel: new instrument is not done"));
    CHECK(first());   // the same instrument
    CHECK(a.blueprint()["id"].is_null());
    CHECK(title(a) == "Untitled");
    CHECK(a.blueprint()["dirty"] == true);
    go_on(t, "discard");
    // Don't Save: the new blueprint, and the first one was never written.
    CHECK(app_says(a.app, "[save] Don't Save: Untitled is left unsaved"));
    REQUIRE(eventually(a.app, [&] { return !first(); }));
    CHECK(title(a) == "Untitled");
    CHECK(a.blueprint()["id"].is_null());
    CHECK_FALSE(fs::exists(t.str("ws/instruments/untitled")));
    go_on(t, "save");
    // Save: the Save dialog takes the name Beta and writes beta, then the new blueprint.
    CHECK(eventually(a.app, [&] { return fs::exists(t.str("ws/instruments/beta/beta.blueprint.toml")); }));
    // The file can exist before the Save prompt resumes New Instrument.
    REQUIRE(eventually(a.app, [&] {
        const size_t saved = a.app.text.find("[session] command instrument.save (ui)\n");
        return saved != std::string::npos &&
            a.app.text.find("[session] command blueprint.new (ui)\n", saved) != std::string::npos;
    }));
    CHECK(title(a) == "Untitled");
    CHECK(a.blueprint()["id"].is_null());
    {
        std::ifstream f(t.str("ws/instruments/beta/beta.blueprint.toml"));
        const std::string saved((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK(saved.find("Beta") != std::string::npos);
    }
    REQUIRE(script_ended(a.app));
    CHECK_MESSAGE(a.app.text.find("[ui] done") != std::string::npos, a.app.text);
    // A hidden app's SIGTERM never asks, with the third instrument unsaved.
    const size_t asked = a.count("[save] Save changes to");
    a.app.stop();
    CHECK_MESSAGE(a.app.wait() == 0, a.app.text);
    CHECK(a.count("[save] Save changes to") == asked);
}

// ⌘S while the Save dialog of a first save is open does nothing, as a macOS
// app's Save does nothing while a sheet shows: the name typed in the dialog
// stays, its Save ends the question, and then F3 and the window's close ask
// again (a second offer once took the dialog's callback, and the question never
// ended).
TEST_CASE("app save: the Save dialog of a first save ignores Cmd+S; its Save ends the question, and F3 and the close "
          "still ask") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("save-dialog-key");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    const std::string script = kNewDraft + "wait-file " + t.str("n1") +
                               ";key f3;save until;save save;dialog Save Instrument;key cmd+a;type Kept;key cmd+s;"
                               "dialog Save Instrument;key enter;wait-file " + t.str("n2") +
                               ";key f3;save until;save cancel;wait-file " + t.str("close") +
                               ";close;save until;save dont-save";
    SaveApp a;
    if (!a.start(env, t, script)) return;
    auto title = [&](SaveApp& app) { return app.blueprint()["json"]["instrument"]["title"]; };
    CHECK(eventually(a.app, [&] { return title(a) == "Untitled"; }));
    go_on(t, "n1");
    // The dialog's Save writes the name typed before ⌘S, then F3 makes the new one.
    CHECK(eventually(a.app, [&] { return fs::exists(t.str("ws/instruments/kept/kept.blueprint.toml")); }));
    {
        std::ifstream f(t.str("ws/instruments/kept/kept.blueprint.toml"));
        const std::string saved((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK(saved.find("Kept") != std::string::npos);
    }
    CHECK(eventually(a.app, [&] { return title(a) == "Untitled" && a.blueprint()["id"].is_null(); }));
    go_on(t, "n2");
    // F3 asks again, so the question ended.
    REQUIRE(app_says(a.app, "[save] Cancel: new instrument is not done"));
    CHECK(eventually(a.app, [&] { return a.count("[save] Save changes to Untitled? waiting") >= 2; }));
    go_on(t, "close");
    CHECK_MESSAGE(script_exit(a.app) == 0, a.app.text);
    CHECK(a.app.text.find("[save] Don't Save: Untitled is left unsaved") != std::string::npos);
}

TEST_CASE("app save: the Save dialog of a first save keeps frames moving while the workspace is locked") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("save-dialog-lock");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    const std::string script = kNewDraft + "worker idle;key cmd+s;dialog Save Instrument;"
                               "key cmd+a;type Locked;touch " + t.str("ready") + ";wait-file " + t.str("held") +
                               ";key enter;worker busy;touch " + t.str("frame") + ";wait-file " + t.str("release") +
                               ";tab marks locked none;quit";
    SaveApp a;
    if (!a.start(env, t, script)) return;
    a.reach(t, "ready");
    {
        std::error_code ec;
        caliper_workspace::WorkspaceLock hold(t.str("ws"), ec);
        REQUIRE_FALSE(ec);
        go_on(t, "held");
        a.reach(t, "frame");
        CHECK_FALSE(fs::exists(t.str("ws/instruments/locked/locked.blueprint.toml")));
    }
    go_on(t, "release");
    CHECK_MESSAGE(script_exit(a.app) == 0, a.app.text);
    CHECK(a.app.text.find("[ui] done") != std::string::npos);
    CHECK(fs::exists(t.str("ws/instruments/locked/locked.blueprint.toml")));
}

TEST_CASE("app save: the Save dialog of a first save cannot start after the question's document changes") {
    const Env env = test_env();
    if (!env.ok) return;
    std::string answer;
    SUBCASE("Save") { answer = "save"; }
    SUBCASE("Don't Save") { answer = "dont-save"; }
    TempDir t("save-question-replaced");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    const std::string script = kNewDraft + "press page:new-instrument;save until;touch " + t.str("question") +
                               ";wait-file " + t.str("replaced") + ";save " + answer;
    SaveApp a;
    if (!a.start(env, t, script)) return;
    a.reach(t, "question");
    ok(a.port, a.token, "blueprint.new", {{"title", "Replacement"}});
    go_on(t, "replaced");
    CHECK(app_says(a.app, "[save] Cancel: new instrument is not done"));
    CHECK(a.blueprint()["json"]["instrument"]["title"] == "Replacement");
    CHECK(a.blueprint()["id"].is_null());
    CHECK_FALSE(fs::exists(t.str("ws/instruments/replacement")));
    REQUIRE(script_ended(a.app));
    a.app.stop();
    CHECK_MESSAGE(a.app.wait() == 0, a.app.text);
}

// The Save dialog names the open document that was never saved. When another
// document replaces it (an approved agent's blueprint.new, the person's own
// token here), the dialog closes as Cancel does, so the name and the save never
// go to the other document.
TEST_CASE("app save: the Save dialog of a first save closes when another document replaces the open one") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("save-dialog-replaced");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    const std::string script = kNewDraft + "wait-file " + t.str("n1") +
                               ";press page:new-instrument;save until;save save;dialog Save Instrument;key cmd+a;type Mine;touch " +
                               t.str("d1");
    SaveApp a;
    if (!a.start(env, t, script)) return;
    auto title = [&](SaveApp& app) { return app.blueprint()["json"]["instrument"]["title"]; };
    CHECK(eventually(a.app, [&] { return title(a) == "Untitled"; }));
    go_on(t, "n1");
    a.reach(t, "d1");
    ok(a.port, a.token, "blueprint.new", {{"title", "Other"}});
    CHECK(app_says(a.app, "[save] Cancel: new instrument is not done"));
    CHECK(title(a) == "Other");
    CHECK(a.blueprint()["id"].is_null());
    CHECK_FALSE(fs::exists(t.str("ws/instruments/mine")));
    CHECK_FALSE(fs::exists(t.str("ws/instruments/other")));
    REQUIRE(script_ended(a.app));
    CHECK_MESSAGE(a.app.text.find("[ui] done") != std::string::npos, a.app.text);
    a.app.stop();
    CHECK_MESSAGE(a.app.wait() == 0, a.app.text);
}

// Another instrument opens from its tab in the workspace: the start screen
// lists projects only.
TEST_CASE("app save: opening another instrument from its tab over unsaved changes asks first; the open project shows "
          "the open instrument with its changes; an agent's launch never asks") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("save-open");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    const std::string home = "press page:home;page landing;";
    const std::string script = "patience event;wait-file " + t.str("b0") + ";page blueprint;press tab:two;save until;touch " +
                               t.str("b1") + ";wait-file " + t.str("save-one") +
                               ";save save;page blueprint;tab two;touch " + t.str("b2") + ";wait-file " +
                               t.str("b2go") + ";" + home + "key enter;page blueprint;tab two;touch " + t.str("b3");
    SaveApp a;
    if (!a.start(env, t, script)) return;
    ok(a.port, a.token, "blueprint.new", {{"title", "One"}});
    ok(a.port, a.token, "instrument.save");
    ok(a.port, a.token, "blueprint.new", {{"title", "Two"}});
    ok(a.port, a.token, "instrument.save");
    CHECK(ok(a.port, a.token, "instrument.open", {{"id", "one"}})["title"] == "One");
    retitle(a, "One", "One edited");
    CHECK(a.blueprint()["dirty"] == true);
    go_on(t, "b0");

    // Two from its tab: the question first, and One stays open meanwhile.
    a.reach(t, "b1");
    CHECK(a.blueprint()["id"] == "one");
    CHECK(app_says(a.app, "[save] Save changes to One edited? waiting"));
    // Save: One is written with its change, then Two opens.
    go_on(t, "save-one");
    a.reach(t, "b2");
    CHECK(a.blueprint()["id"] == "two");
    {
        std::ifstream f(t.str("ws/instruments/one/one.blueprint.toml"));
        const std::string saved((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK(saved.find("One edited") != std::string::npos);
    }
    // Two edited, Home, then the project again from the landing: the open
    // instrument's own page, changes and all, and no question.
    retitle(a, "Two", "Two edited");
    const size_t asked = a.count("[save] Save changes to");
    go_on(t, "b2go");
    a.reach(t, "b3");
    CHECK(a.blueprint()["id"] == "two");
    CHECK(a.blueprint()["dirty"] == true);
    CHECK(a.blueprint()["text"].get<std::string>().find("Two edited") != std::string::npos);
    CHECK(a.count("[save] Save changes to") == asked);
    // An agent's launch (Caliper API here) is not the person's: no question.
    CHECK(ok(a.port, a.token, "app.launch", {{"id", "local.one"}})["id"] == "local.one");   // the manifest's id
    CHECK(eventually(a.app, [&] { return a.blueprint()["id"] == "one"; }));
    CHECK(a.count("[save] Save changes to") == asked);
    // The person's own launches asked the question and put up no card.
    CHECK(a.app.text.find("[approval]") == std::string::npos);
    REQUIRE(script_ended(a.app));
    CHECK_MESSAGE(a.app.text.find("[ui] done") != std::string::npos, a.app.text);
    a.app.stop();
    CHECK_MESSAGE(a.app.wait() == 0, a.app.text);
}

TEST_CASE("app restore: opening the project opens the recovered edits and both history stacks") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("restore");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));

    SaveApp first;
    if (!first.start(env, t)) return;
    ok(first.port, first.token, "blueprint.new", {{"title", "Board"}});
    ok(first.port, first.token, "source.add", {{"id", "entropy"}, {"catalog", "live:attn.entropy"}});
    ok(first.port, first.token, "panel.create",
       {{"id", "heads"}, {"primitive", "heatmap"}, {"bind", {{"values", "entropy"}}}});
    ok(first.port, first.token, "instrument.save");
    const size_t saved_steps = ok(first.port, first.token, "history.list").at("undo").size();
    const json saved = first.blueprint();
    retitle(first, "Board", "First edit");
    const json edited = first.blueprint();
    retitle(first, "First edit", "Second edit");
    const json second_edit = first.blueprint();
    ok(first.port, first.token, "history.undo");
    const auto stacks = ok(first.port, first.token, "history.list");
    REQUIRE_FALSE(stacks.at("undo").empty());
    REQUIRE(stacks.at("redo").size() == 1);
    REQUIRE(first.app.stop());
    REQUIRE(first.app.wait() == 0);

    SaveApp resumed;
    const std::string script = "patience event;page landing;setup dismiss;landing section projects;wait-file " +
        t.str("open") + ";key enter;page blueprint;tab marks board unsaved;touch " + t.str("opened");
    if (!resumed.start(env, t, script)) return;
    auto history = [&] { return ok(resumed.port, resumed.token, "history.list"); };
    REQUIRE(history() == stacks);
    go_on(t, "open");
    resumed.reach(t, "opened");
    REQUIRE(resumed.blueprint() == edited);
    REQUIRE(history() == stacks);
    auto step = [&](const char* direction) { ok(resumed.port, resumed.token, direction); };
    step("history.undo");
    CHECK(resumed.blueprint() == saved);
    for (size_t i = 0; i < saved_steps; ++i) step("history.undo");
    CHECK(history().at("undo").empty());
    for (size_t i = 0; i < saved_steps; ++i) step("history.redo");
    step("history.redo");
    CHECK(resumed.blueprint() == edited);
    step("history.redo");
    CHECK(resumed.blueprint() == second_edit);
    CHECK(history().at("redo").empty());
    REQUIRE(resumed.app.stop());
    CHECK(resumed.app.wait() == 0);
}

TEST_CASE("app save: closing the window over unsaved changes asks first; Cancel keeps the app running, Don't Save "
          "quits") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("save-close");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    const std::string script = "patience event;wait-file " + t.str("c0") + ";close;save until;touch " + t.str("c1") +
                               ";save cancel;wait-file " + t.str("c2go") +
                               ";close;save dont-save";
    SaveApp a;
    if (!a.start(env, t, script)) return;
    ok(a.port, a.token, "blueprint.new", {{"title", "Draft"}});
    go_on(t, "c0");
    a.reach(t, "c1");
    CHECK_FALSE(a.app.exited());   // still running: the question holds the close back
    CHECK(app_says(a.app, "[save] Save changes to Draft? waiting"));
    REQUIRE(app_says(a.app, "[save] Cancel: quit is not done"));
    CHECK_FALSE(a.app.exited());   // Cancel: it runs on
    CHECK(a.blueprint()["id"].is_null());
    CHECK(a.blueprint()["json"]["instrument"]["title"] == "Draft");
    go_on(t, "c2go");
    CHECK_MESSAGE(script_exit(a.app) == 0, a.app.text);   // Don't Save: it quits
    CHECK(a.app.text.find("[save] Don't Save") != std::string::npos);
    CHECK_FALSE(fs::exists(t.str("ws/instruments/draft")));
}

// ---- an agent's launch of a dashboard over unsaved changes ----

namespace {

// POST /v0/instruments/<id>/launch with `token`.
Http launch_v0(uint16_t port, const std::string& token, const std::string& id) {
    return http(port, "POST", "/v0/instruments/" + id + "/launch", token);
}

// The app lists the workspace's instrument `id` (after an instrument.save it rescans).
bool lists(SaveApp& a, const std::string& id) {
    return eventually(a.app, [&] {
        const Http r = http(a.port, "GET", "/v0/instruments", a.token);
        return r.status == 200 && r.body.find("\"" + id + "\"") != std::string::npos;
    });
}

}  // namespace

TEST_CASE("app save: closing the window asks about the draft while a workspace scan runs") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("save-busy");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    const std::string script = "patience event;wait-file " + t.str("c0") + ";worker busy;close;save until;touch " + t.str("c1") +
                               ";worker idle;save cancel";
    SaveApp a;
    if (!a.start(env, t, script)) return;
    ok(a.port, a.token, "blueprint.new", {{"title", "Draft"}});
    {
        std::error_code ec;
        caliper_workspace::WorkspaceLock hold(t.str("ws"), ec);
        REQUIRE_FALSE(ec);
        const auto scan = command(a.port, a.token, "instrument.list");
        REQUIRE(scan.at("result").contains("job"));
        go_on(t, "c0");
        a.reach(t, "c1");
        CHECK_FALSE(a.app.exited());
        CHECK(app_says(a.app, "[save] Save changes to Draft? waiting"));
    }
    REQUIRE(app_says(a.app, "[save] Cancel: quit is not done"));
    CHECK_FALSE(a.app.exited());   // Cancel: it runs on
    CHECK(a.blueprint()["id"].is_null());
    CHECK(a.blueprint()["json"]["instrument"]["title"] == "Draft");
    a.app.stop();
    CHECK_MESSAGE(a.app.wait() == 0, a.app.text);
}

namespace {

// The approval id of the newest card line "[approval] <id> <name> (<origin>) waiting".
std::string waiting_card(const Proc& app, const std::string& name, const std::string& origin) {
    const std::string tail = " " + name + " (" + origin + ") waiting";
    const size_t at = app.text.rfind(tail);
    if (at == std::string::npos) return {};
    const size_t start = app.text.rfind("[approval] ", at);
    if (start == std::string::npos) return {};
    return app.text.substr(start + 11, at - start - 11);
}

}  // namespace

TEST_CASE("app launch: the answer to an outside agent's launch over unsaved work says it waits for the person's "
          "approval, and the approval can be looked up") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("launch-reply");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    const std::string decisions = t.str("decisions");
    std::ofstream(decisions).flush();
    SaveApp a;
    {
        std::vector<std::string> e = app_env(env, t);
        e.push_back(std::string(caliper_env::kTestApprovals) + "=" + decisions);
        REQUIRE(a.app.start(env.exe,
                            caliper_test::with_api(t.path, {"--hidden", "--instruments", env.instruments, "--workspace", t.str("ws")}),
                            e));
        if (!renderer_ready(a.app)) {
            a.app.stop();
            a.app.wait();
            return;
        }
        REQUIRE_MESSAGE(a.app.read_until("[api] Instruments in a browser"), a.app.text);
        a.port = json::parse(std::ifstream(t.str("data") + "/api.json"), nullptr, false)["port"].get<uint16_t>();
        a.token = caliper_test::api_token(t.path);
        REQUIRE(a.token.size() >= 22);
    }
    const std::string shared = json::parse(std::ifstream(t.str("data") + "/api.json")).at("token");
    REQUIRE(shared != a.token);
    const caliper_test::McpConnection connection(a.port, shared);
    ok(a.port, a.token, "blueprint.new", {{"title", "One"}});
    ok(a.port, a.token, "instrument.save");
    ok(a.port, a.token, "blueprint.new", {{"title", "Two"}});
    ok(a.port, a.token, "instrument.save");
    REQUIRE(lists(a, "local.one"));
    REQUIRE(lists(a, "local.two"));
    // Both MCP tokens require approval over edits. The connection token
    // also identifies the caller for approval.result.
    for (const auto& mcp : {shared, connection.token()}) {
        CHECK(ok(a.port, a.token, "instrument.open", {{"id", "one"}})["title"] == "One");

        CHECK(a.blueprint()["dirty"] == false);
        const auto previous = waiting_card(a.app, "instrument.open", "mcp");
        // A saved blueprint needs no approval.
        {
            const Http r = launch_v0(a.port, mcp, "local.two");
            REQUIRE(r.status == 200);
            const json j = json::parse(r.body);
            CHECK(j["status"] == "ACTIVE");
            CHECK_FALSE(j.contains("note"));
        }
        CHECK(eventually(a.app, [&] { return a.blueprint()["id"] == "two"; }));

        CHECK(waiting_card(a.app, "instrument.open", "mcp") == previous);

        // Held, through POST /v0/instruments/{id}/launch: PENDING_APPROVAL with a note,
        // and the card's approval is pending; approved, the blueprint is open.
        retitle(a, "Two", "Two edited");
        {
            const Http r = launch_v0(a.port, mcp, "local.one");
            REQUIRE(r.status == 200);
            const json j = json::parse(r.body);
            CHECK_MESSAGE(j["status"] == "PENDING_APPROVAL", r.body);
            CHECK(j["already_open"] == false);
            CHECK(j.value("note", std::string()).find("approval") != std::string::npos);
            CHECK(j.value("note", std::string()).find("blueprint.get") != std::string::npos);
        }
        std::string id;
        REQUIRE_MESSAGE(eventually(a.app, [&] {
            id = waiting_card(a.app, "instrument.open", "mcp");
            return !id.empty() && id != previous;
        }), a.app.text);
        {
            const Http r = http(a.port, "GET", "/v0/approvals/" + id, a.token);
            REQUIRE(r.status == 200);
            const json j = json::parse(r.body);
            CHECK(j["state"] == "pending");
            CHECK(j["name"] == "instrument.open");
            CHECK(j["origin"] == "mcp");
        }
        CHECK(a.blueprint()["id"] == "two");
        CHECK(a.blueprint()["dirty"] == true);
        std::ofstream(decisions, std::ios::app) << "approve instrument.open mcp\n";
        CHECK(eventually(a.app, [&] { return a.blueprint()["id"] == "one"; }));
        const auto approval_reply = [&](const std::string& approval) {
            // Only a connection with its own token can read the result.
            const auto reply = http(a.port, "POST", "/v0/commands/approval.result", mcp,
                                    json{{"approval", approval}}.dump());
            REQUIRE(reply.status == 200);
            return json::parse(reply.body).at("result").at("response");
        };
        if (mcp == connection.token()) CHECK(approval_reply(id).at("ok") == true);

        // Held, through app.launch: the same answer; denied, the blueprint is unchanged.
        retitle(a, "One", "One edited");
        {
            const Http r = http(a.port, "POST", "/v0/commands/app.launch", mcp, json{{"id", "local.two"}}.dump());
            REQUIRE(r.status == 200);
            const json env_ = json::parse(r.body);
            REQUIRE_MESSAGE(env_["ok"] == true, r.body);
            CHECK(env_["result"]["status"] == "PENDING_APPROVAL");
            CHECK(env_["result"].value("note", std::string()).find("approval") != std::string::npos);
        }
        std::string id2;
        REQUIRE_MESSAGE(eventually(a.app, [&] {
                            id2 = waiting_card(a.app, "instrument.open", "mcp");
                            return !id2.empty() && id2 != id;
                        }),
                        a.app.text);
        const auto approvals = [&](json args) {
            args["kinds"] = {"approval"};
            return json::parse(http(a.port, "POST", "/v0/commands/events.wait", a.token, args.dump()).body).at("result");
        };
        auto page = approvals({{"snapshot", true}});
        std::ofstream(decisions, std::ios::app) << "deny instrument.open mcp\n";
        bool denied = false;
        while (!denied) {
            page = approvals({{"cursor", page.at("cursor")}, {"session", page.at("session")}, {"follow", true}});
            for (const auto& event : page.at("events"))
                if (event.at("approval") == id2) {
                    REQUIRE(event.at("state") == "denied");
                    denied = true;
                }
        }
        if (mcp == connection.token()) CHECK(approval_reply(id2).at("ok") == false);
        CHECK(a.blueprint()["id"] == "one");
        CHECK(a.blueprint()["dirty"] == true);

        // The person's own token opens the instrument directly.
        {
            const Http r = launch_v0(a.port, a.token, "local.two");
            REQUIRE(r.status == 200);
            CHECK(json::parse(r.body)["status"] == "ACTIVE");
        }
        CHECK(eventually(a.app, [&] { return a.blueprint()["id"] == "two"; }));
        CHECK(a.count("instrument.open (api) waiting") == 0);
    }
    a.app.stop();
    CHECK_MESSAGE(a.app.wait() == 0, a.app.text);
}

TEST_CASE("app launch: an in-app agent's launch of a dashboard over unsaved changes waits on an approval card") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("launch-agent");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    // A first run saves the dashboard One into the workspace.
    {
        SaveApp first;
        if (!first.start(env, t)) return;
        ok(first.port, first.token, "blueprint.new", {{"title", "One"}});
        ok(first.port, first.token, "instrument.save");
        first.app.stop();
        REQUIRE(first.app.wait() == 0);
    }
    // The second starts a new blueprint, unsaved, then launches One from the
    // origin agent, as the side chat's agent's app.launch arrives.
    const std::string script = t.str("script.jsonl");
    std::ofstream(script) << R"({"name": "blueprint.new", "args": {"title": "Draft"}})" << "\n"
                          << R"({"name": "app.launch", "args": {"id": "local.one"}, "origin": "agent"})" << "\n";
    const std::string decisions = t.str("decisions");
    std::ofstream(decisions).flush();
    Proc app;
    std::vector<std::string> e = app_env(env, t);
    e.push_back(std::string(caliper_env::kCommandScript) + "=" + script);
    e.push_back(std::string(caliper_env::kTestApprovals) + "=" + decisions);
    REQUIRE(app.start(env.exe, caliper_test::with_api(t.path, {"--hidden", "--instruments", env.instruments, "--workspace", t.str("ws")}),
                      e));
    REQUIRE_MESSAGE(app.read_until("[api] Instruments in a browser"), app.text);
    const json api = json::parse(std::ifstream(t.str("data") + "/api.json"), nullptr, false);
    REQUIRE(api.is_object());
    const uint16_t port = api["port"].get<uint16_t>();
    const std::string token = caliper_test::api_token(t.path);
    REQUIRE_MESSAGE(app_says(app, "instrument.open (agent) waiting"), app.text);
    CHECK(ok(port, token, "blueprint.get")["id"].is_null());
    CHECK(ok(port, token, "blueprint.get")["json"]["instrument"]["title"] == "Draft");
    std::ofstream(decisions, std::ios::app) << "approve instrument.open agent\n";
    CHECK(eventually(app, [&] { return ok(port, token, "blueprint.get")["id"] == "one"; }));
    app.stop();
    CHECK_MESSAGE(app.wait() == 0, app.text);
}

TEST_CASE("app live: a capture for a script has the views of the live page and not its bars") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("capture");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    Proc producer;
    const std::string link = start_producer(producer, env);
    // The input script ends when the page has drawn data in both views.
    const std::vector<std::string> views = {"entropy.l0", "attn.entropy"};
    std::vector<std::string> e = app_env(env, t);
    e.push_back(std::string(caliper_env::kTestUi) + "=where " + views[0] + ";where " + views[1]);
    Proc app;
    REQUIRE(app.start(env.exe, caliper_test::with_api(t.path, {"--hidden", "--instruments", env.instruments, "--url", "-",
                                                               "--workspace", t.str("ws")}), e, link + "\n"));
    if (!renderer_ready(app)) return;
    REQUIRE_MESSAGE(app.read_until("[api] Instruments in a browser"), app.text);
    const uint16_t port = json::parse(std::ifstream(t.str("data/api.json"))).at("port").get<uint16_t>();
    REQUIRE_MESSAGE(script_ended(app), app.text);
    REQUIRE_MESSAGE(app.text.find("[ui] done") != std::string::npos, app.text);

    const json result = ok(port, caliper_test::api_token(t.path), "capture.frame");
    const auto pixels = check_png(result);
    const auto width = result.at("width").get<std::size_t>();
    const auto background = pixels.front();
    const auto empty = [&](auto first, auto last) { return std::all_of(first, last, [&](auto p) { return p == background; }); };
    // The first row is in the page bar and the last one in the status bar.
    CHECK(empty(pixels.begin(), pixels.begin() + width));
    CHECK(empty(pixels.end() - width, pixels.end()));
    for (const auto& view : views) {
        CAPTURE(view);
        const std::string mark = "[ui] where " + view + " area ";
        float x, y, w, h, scale;
        std::istringstream line(app.text.substr(app.text.find(mark) + mark.size()));
        std::string word;
        line >> x >> y >> w >> h >> word >> scale;
        REQUIRE(bool(line));
        // The middle row of the data area.
        const auto row = pixels.begin() + std::ptrdiff_t((y + h / 2) * scale) * width;
        CHECK_FALSE(empty(row + std::ptrdiff_t(x * scale), row + std::ptrdiff_t((x + w) * scale)));
    }
    app.stop();
    CHECK_MESSAGE(app.wait() == 0, app.text);
    producer.stop();
    CHECK(producer.wait() == 0);
}

TEST_CASE("app live: attention entropy per layer, from a live stream, on the blueprint page while it trains") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("entropy");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    const std::string decisions = t.str("decisions");
    std::ofstream(decisions).flush();
    std::vector<std::string> settings = app_env(env, t);
    settings.push_back(std::string(caliper_env::kTestApprovals) + "=" + decisions);
    Proc producer;
    const std::string link = start_producer(producer, env);
    Proc app;
    REQUIRE(app.start(env.exe, caliper_test::with_api(t.path, {"--hidden", "--instruments", env.instruments, "--url", "-",
                                                               "--workspace", t.str("ws")}), settings, link + "\n"));
    if (!renderer_ready(app)) return;
    REQUIRE_MESSAGE(app.read_until("[api] Instruments in a browser"), app.text);
    const json api = json::parse(std::ifstream(t.str("data/api.json")));
    const uint16_t port = api.at("port").get<uint16_t>();
    const std::string token = caliper_test::api_token(t.path);
    REQUIRE(token.size() >= 22);
    CHECK(token != api.at("token").get<std::string>());

    // The catalog gets a rate when snapshots reach the app.
    std::map<std::string, json> live;
    // The wait ends when the app or the producer ended, because no snapshot can come then.
    for (;;) {
        live = live_entries(port, token);
        if (live.count("live:attn") && live.count("live:attn.entropy") && live["live:attn"]["rate_hz"].is_number() &&
            live["live:attn"]["rate_hz"].get<double>() > 0.0)
            break;
        if (app.eof || app.exited() || producer.eof || producer.exited()) break;
        app.read_some(50);
        producer.read_some(0);
    }
    INFO(json(live).dump());
    INFO(app.text);
    REQUIRE(live.count("live:attn") == 1);
    REQUIRE(live.count("live:attn.entropy") == 1);
    REQUIRE(live.count("live:entropy.l0") == 1);
    // The producer defaults to six layers, eight heads and 64 tokens.
    CHECK(live["live:attn"]["shape"] == json::array({6, 64, 64}));
    CHECK(live["live:attn.entropy"]["shape"] == json::array({6, 8}));
    // A rate exists once snapshots arrived; its value follows the producer's speed.
    CHECK(live["live:attn"]["rate_hz"].get<double>() > 0.0);
    CHECK(live["live:attn"]["wire"] == true);

    // The client saves a live binding, then reads the saved file while
    // the app consumes new snapshots on the frame thread.
    ok(port, token, "blueprint.new", {{"title", "Attention entropy"}});
    ok(port, token, "source.add", {{"id", "entropy"}, {"catalog", "live:attn.entropy"}});
    ok(port, token, "panel.create",
       {{"id", "heads"}, {"primitive", "heatmap"}, {"bind", {{"values", "entropy"}}}});
    ok(port, token, "instrument.save");
    auto open_entropy = [&] {
        CHECK(ok(port, token, "instrument.open", {{"id", "attention-entropy"}})["title"] == "Attention entropy");
        REQUIRE(eventually(app, [&] {
            return ok(port, token, "panel.data", {{"panel", "heads"}})["data"].is_object();
        }));
    };
    open_entropy();
    check_png(ok(port, token, "capture.frame"));
    const std::string updated = next_update(app, port, token, "");
    REQUIRE_FALSE(updated.empty());

    // Launching another instrument keeps the stream attached: only Detach on the
    // live page ends it. The catalog keeps the live sources, which keep
    // arriving, and the blueprint opened again draws live data.
    // The library starts native code, so the launch waits for a card, also from the person's own scripts.
    const Http held = http(port, "POST", "/v0/commands/app.launch", token, json{{"id", "ai.caliperapp.hello-world"}}.dump());
    REQUIRE(held.status == 200);
    CHECK_MESSAGE(json::parse(held.body)["error"]["code"] == "command.needs_approval", held.body);
    std::ofstream(decisions, std::ios::app) << "approve app.launch api\n";
    CHECK(eventually(app, [&] {
        const auto instruments = ok(port, token, "app.instruments")["instruments"];
        return std::any_of(instruments.begin(), instruments.end(), [](const auto& entry) {
            return entry["id"] == "ai.caliperapp.hello-world" && entry["status"] == "ACTIVE";
        });
    }));
    CHECK(next_update(app, port, token, updated) != updated);
    CHECK(app.text.find("[live] detached") == std::string::npos);
    open_entropy();
    check_png(ok(port, token, "panel.render", {{"id", "heads"}}));

    // Quitting while attached detaches on the way out.
    app.stop();
    CHECK_MESSAGE(app.wait() == 0, app.text);
    CHECK(app.text.find("[live] detached") != std::string::npos);
    CHECK(app.text.find("[session] command instrument.open (api)") != std::string::npos);
    producer.stop();
    CHECK(producer.wait() == 0);
}
