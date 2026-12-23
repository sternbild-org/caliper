// The acceptance case "plot attention entropy per layer while it trains" in
// the hidden app (the hidden-app pattern of docs/development/testing.md).
// caliper-attention-producer (tests/support/live_attention_producer.cpp) stands in for
// a training script: a hub of its own and a producer that streams a model's
// attention as it sharpens. The app attaches to it with --url, and the test,
// through Caliper API's command endpoints alone, builds a blueprint over the live
// sources, opens it on the blueprint page, and checks that the frame and the
// heatmap panel change from one capture to the next while the stream runs,
// that the catalog shows the live sources with their shapes and rates, and
// that launching another instrument keeps the stream attached. POSIX with Metal
// only; without Metal the case is skipped.
//
// The other cases drive the hidden app's landing screen and live page through
// CALIPER_TEST_BLUEPRINT_UI beside one or two producers: F4 listing a stream from
// its stream file, the attachment kept across Home and the blueprint page until
// Detach, a second stream replacing the first, a stream that ends while
// the landing shows, quitting while attached, and files dropped on the live
// page. The "app save" cases drive "Save changes to <name>?" the same way:
// F3 New dashboard, opening another dashboard from the landing, and closing
// the window, each over unsaved changes.
//
// CALIPER_TEST_SHOTS=<folder> saves the two captures there as
// live-entropy-a.png and live-entropy-b.png, and CALIPER_TEST_WINDOW=<W>x<H>
// sets the window's size in points: the capture script uses both.
#include <doctest/doctest.h>

#include "core/workspace/workspace_files.h"
#include "protocol/env_gen.h"
#include "../support/test_proc.h"
#include "../support/test_temp.h"
#include "../support/mcp_connection.h"
#include "../support/test_wait.h"

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <future>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using nlohmann::json;
using namespace std::chrono_literals;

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

std::string unb64(const std::string& in) {
    std::string out;
    unsigned val = 0;
    int bits = -8;
    for (unsigned char c : in) {
        int d;
        if (c >= 'A' && c <= 'Z') d = c - 'A';
        else if (c >= 'a' && c <= 'z') d = c - 'a' + 26;
        else if (c >= '0' && c <= '9') d = c - '0' + 52;
        else if (c == '+') d = 62;
        else if (c == '/') d = 63;
        else break;
        val = (val << 6) + d;
        bits += 6;
        if (bits >= 0) {
            out.push_back(char((val >> bits) & 0xFF));
            bits -= 8;
        }
    }
    return out;
}

struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> px;
    std::string png;
    size_t colours() const {
        std::set<uint32_t> c;
        for (size_t i = 0; i + 3 < px.size() && c.size() <= 4096; i += 4) {
            uint32_t v;
            std::memcpy(&v, &px[i], 4);
            c.insert(v);
        }
        return c.size();
    }
};

Image decode(const json& result) {
    Image img;
    img.png = unb64(result["png_base64"].get<std::string>());
    int n = 0;
    unsigned char* px =
        stbi_load_from_memory((const unsigned char*)img.png.data(), (int)img.png.size(), &img.w, &img.h, &n, 4);
    REQUIRE(px != nullptr);
    img.px.assign(px, px + (size_t)img.w * img.h * 4);
    stbi_image_free(px);
    return img;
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
    std::string window, shots;   // CALIPER_TEST_WINDOW, CALIPER_TEST_SHOTS ("" when unset)
    bool ok = false;
};

Env test_env() {
    Env e;
    const char* exe = std::getenv(caliper_env::kTestCaliperExe);
    const char* producer = std::getenv(caliper_env::kTestProducerExe);
    const char* instruments = std::getenv(caliper_env::kTestInstruments);
    if (!exe || !*exe || !producer || !*producer || !instruments || !*instruments) return e;
    e.exe = exe;
    e.producer = producer;
    e.instruments = instruments;
    if (const char* w = std::getenv(caliper_env::kTestWindow); w && *w) e.window = w;
    if (const char* d = std::getenv(caliper_env::kTestShots); d && *d) e.shots = d;
    e.ok = true;
    return e;
}

// A producer: its hub's stream link (with its token) once it listens.
// `stream_dir`, when not empty, is where it writes its stream file.
std::string start_producer(Proc& p, const Env& env, const std::string& stream_dir = {}) {
    std::vector<std::string> args = {"--layers", "4", "--heads", "4", "--tokens", "32", "--hz", "8"};
    if (!stream_dir.empty()) {
        args.push_back("--stream-file");
        args.push_back(stream_dir);
    }
    REQUIRE(p.start(env.producer, args, {}));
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

// Waits until the app's output holds `needle`, reading as it goes. False when the app ended or its
// input script stopped first.
bool app_says(Proc& app, const std::string& needle) {
    return eventually(app, [&] { return app.text.find(needle) != std::string::npos; });
}

// The token of the app's start line ("with the session token <t>").
std::string start_token(const Proc& app) {
    const std::string mark = "with the session token ";
    const size_t at = app.text.find(mark);
    if (at == std::string::npos) return {};
    size_t e = at + mark.size();
    while (e < app.text.size() &&
           (std::isalnum((unsigned char)app.text[e]) || app.text[e] == '_' || app.text[e] == '-'))
        ++e;
    return app.text.substr(at + mark.size(), e - at - mark.size());
}

// A shot's name for CALIPER_TEST_SHOTS: fix-<what>-<W>x<H>.
std::string shot_name(const Env& env, const std::string& what) {
    return "fix-" + what + "-" + (env.window.empty() ? std::string("800x500") : env.window);
}

// The app's environment: data, workspace's instruments and window size, the
// input script and its shots folder.
std::vector<std::string> app_env(const Env& env, const TempDir& t, const std::string& script,
                                 const std::string& shots) {
    return {std::string(caliper_env::kDataDir) + "=" + t.str("data"),
            std::string(caliper_env::kUserInstrumentsDir) + "=" + t.str("user-instruments"),
            std::string(caliper_env::kWindowSize) + "=" + (env.window.empty() ? std::string("800x500") : env.window),
            std::string(caliper_env::kTestBlueprintUi) + "=" + script,
            std::string(caliper_env::kTestBlueprintUiShots) + "=" + shots};
}

// Skips the case without Metal; true when it runs.
bool has_metal(Proc& app) {
    app.read_until("[renderer] ");
    app.read_until("\n");
    if (app.text.find("[renderer] metal") != std::string::npos) return true;
    MESSAGE("caliper --hidden: run skipped: no GPU (no Metal device)");
    return false;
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

TEST_CASE("app live: F4 lists a caliper.serve() stream from its stream file, and Enter attaches it without its link") {
    const Env env = test_env();
    if (!env.ok) {
        MESSAGE(caliper_env::kTestCaliperExe << ", " << caliper_env::kTestProducerExe << " or "
                << caliper_env::kTestInstruments << " is not set: run the ctest entry caliper_app_live_f4_stream");
        return;
    }
    TempDir t("f4");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    const std::string shots = env.shots.empty() ? t.str("") : env.shots;
    Proc producer;
    const std::string link = start_producer(producer, env, t.str("data"));
    const std::string token = link.substr(link.find("token=") + 6);
    REQUIRE(token.size() >= 16);
    const std::string list_shot = shot_name(env, "f4-stream");
    const std::string live_shot = shot_name(env, "f4-stream-attached");

    // The person's steps: F4 on the landing, Enter on the listed stream.
    Proc app;
    REQUIRE(app.start(env.exe, {"--hidden", "--instruments", env.instruments, "--workspace", t.str("ws")},
                      app_env(env, t,
                              "patience event;page landing;key f4;item session:attach present;shot " + list_shot +
                                  ";key enter;page live;item page:detach present;shot " +
                                  live_shot + ";quit",
                              shots)));
    if (!has_metal(app)) {
        app.stop();
        app.wait();
        return;
    }
    REQUIRE_MESSAGE(script_ended(app), app.text);
    REQUIRE_MESSAGE(app.text.find("[ui] done") != std::string::npos, app.text);   // a stopped script leaves the app running
    CHECK(app.text.find("[ui] page live") != std::string::npos);
    CHECK(app.text.find("[live] attached: attention_train.py") != std::string::npos);
    CHECK(fs::exists(fs::path(shots) / (list_shot + ".png")));
    CHECK(fs::exists(fs::path(shots) / (live_shot + ".png")));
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
          "sources keeps its data after Home and back (F5 opens Live Page)") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("home");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    const std::string shots = env.shots.empty() ? t.str("") : env.shots;
    Proc producer;
    const std::string link = start_producer(producer, env);
    const std::string back_shot = shot_name(env, "home-attached");
    const std::string live_shot = shot_name(env, "live-detach");
    const std::string script =
        "patience event;page live;click page:home;page landing;item command:live present;shot " + back_shot +
        ";touch " + t.str("home") +
        ";wait-file " + t.str("blueprint-ready") + ";page blueprint;click page:home;page landing;touch " + t.str("home2") +
        ";wait-file " + t.str("back") + ";click page:home;page landing;key f5;page live;item page:detach present;shot " + live_shot + ";touch " +
        t.str("live2") + ";wait-file " + t.str("detach") + ";click page:detach;page landing;touch " + t.str("detached");
    Proc app;
    REQUIRE(app.start(env.exe,
                      {"--hidden", "--instruments", env.instruments, "--url", link, "--api", "--api-port", "0", "--workspace",
                       t.str("ws")},
                      app_env(env, t, script, shots)));
    if (!has_metal(app)) {
        app.stop();
        app.wait();
        return;
    }
    REQUIRE_MESSAGE(app.read_until("[api] Instruments in a browser"), app.text);
    const json api = json::parse(std::ifstream(t.str("data") + "/api.json"), nullptr, false);
    REQUIRE(api.is_object());
    const uint16_t port = api["port"].get<uint16_t>();
    const std::string token = start_token(app);
    REQUIRE(token.size() >= 22);

    // Home from the live page: the stream stays attached, and its sources stay
    // in the catalog and keep arriving on the landing screen.
    script_touches(app, t.str("home"));
    std::string updated;
    REQUIRE(eventually(app, [&] {
        const auto live = live_entries(port, token);
        if (!live.count("live:attn.entropy")) return false;
        updated = live.at("live:attn.entropy").value("updated_at", std::string());
        return !updated.empty();
    }));
    CHECK(eventually(app, [&] {
        const auto live = live_entries(port, token);
        return live.count("live:attn.entropy") &&
               live.at("live:attn.entropy").value("updated_at", std::string()) != updated;
    }));
    CHECK(app.text.find("[live] detached") == std::string::npos);

    // A blueprint over a live source, opened on the blueprint page, then Home and back:
    // its panel follows the stream both times.
    ok(port, token, "blueprint.new", {{"title", "Entropy"}});
    ok(port, token, "source.add", {{"id", "entropy"}, {"catalog", "live:attn.entropy"}});
    ok(port, token, "panel.create",
       {{"id", "heads"}, {"primitive", "heatmap"}, {"title", "Entropy by layer and head"}, {"bind", {{"values", "entropy"}}}});
    ok(port, token, "instrument.save");
    CHECK(ok(port, token, "instrument.open", {{"id", "entropy"}})["title"] == "Entropy");
    auto renders_change = [&] {
        const Image a = decode(ok(port, token, "panel.render", {{"id", "heads"}, {"width", 320}, {"height", 200}}));
        return eventually(app, [&] {
            const Image b = decode(ok(port, token, "panel.render", {{"id", "heads"}, {"width", 320}, {"height", 200}}));
            return b.colours() > 16 && b.px != a.px;
        });
    };
    CHECK(renders_change());
    std::ofstream(t.str("blueprint-ready")).put('\n');
    script_touches(app, t.str("home2"));
    CHECK(app.text.find("[live] detached") == std::string::npos);
    CHECK(live_entries(port, token).count("live:attn.entropy") == 1);
    CHECK(ok(port, token, "instrument.open", {{"id", "entropy"}})["title"] == "Entropy");
    CHECK(renders_change());

    // F5 on the landing returns to the live page of the attached stream;
    // Detach there ends it, and the blueprint's live panel goes offline.
    const Image last_live = decode(ok(port, token, "panel.render", {{"id", "heads"}, {"width", 320}, {"height", 200}}));
    std::ofstream(t.str("back")).put('\n');
    script_touches(app, t.str("live2"));
    CHECK(app.text.find("[live] detached") == std::string::npos);
    std::ofstream(t.str("detach")).put('\n');
    script_touches(app, t.str("detached"));
    CHECK(app_says(app, "[live] detached: attention_train.py"));
    CHECK(eventually(app, [&] { return live_entries(port, token).empty(); }));
    CHECK(ok(port, token, "instrument.open", {{"id", "entropy"}})["title"] == "Entropy");
    const Image offline = decode(ok(port, token, "panel.render", {{"id", "heads"}, {"width", 320}, {"height", 200}}));
    CHECK(offline.px != last_live.px);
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
    // Only the second stream has a row in F4. Enter queues its URL while
    // the workspace is busy. F5 returns to the first stream for Detach.
    start_producer(second, env, t.str("data"));
    REQUIRE(fs::exists(t.str("data/streams/" + std::to_string(second.pid) + ".json")));
    const std::string script =
        "patience event;page live;wait-file " + t.str("held") +
        ";click page:home;page landing;key f4;item session:attach present;worker busy;key enter;page landing;"
        "key f5;page live;worker busy;click page:detach;page landing;worker busy;touch " + t.str("detached") +
        ";worker idle;page landing;touch " + t.str("idle");
    Proc app;
    REQUIRE(app.start(env.exe,
                      {"--hidden", "--instruments", env.instruments, "--url", link, "--api", "--api-port", "0",
                       "--workspace", t.str("ws")},
                      app_env(env, t, script, t.str(""))));
    REQUIRE(has_metal(app));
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
    const auto token = start_token(app);
    // The attach log can still show the endpoint and pid zero. The catalog identifies the producer.
    const std::string first_session = "attention-" + std::to_string(first.pid);
    const bool first_session_ready = wait_for_step([&] {
        const auto live = live_entries(port, token);
        const auto entry = live.find("live:attn.entropy");
        return entry != live.end() && entry->second["origin"].value("session", std::string()) == first_session;
    });
    REQUIRE_MESSAGE(first_session_ready, app.text);
    // The first Home visit starts instrument.list. Hold that scan until the
    // Detach button release takes effect and cancels the queued URL.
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
    // can also defer during startup. Require the deferral after Enter and before F5.
    const auto attached = app.text.find(attached_prefix);
    REQUIRE_MESSAGE(attached != std::string::npos, app.text);
    const auto label = attached + sizeof attached_prefix - 1;
    const auto label_end = app.text.find('\n', label);
    REQUIRE_MESSAGE(label_end != std::string::npos, app.text);
    const std::string first_detach = "[live] detached: " + app.text.substr(label, label_end - label) + '\n';
    const auto enter = app.text.find("[ui] pressed enter\n", attached);
    const auto deferred = app.text.find("[live] stream request deferred\n", enter);
    const auto f5 = app.text.find("[ui] pressed f5\n", enter);
    const auto detached = app.text.find(first_detach, attached);
    const auto clicked = app.text.find("[ui] clicked page:detach\n");
    CHECK_MESSAGE((attached < enter && enter < deferred && deferred < f5 && f5 < detached && detached < clicked &&
                   clicked != std::string::npos),
                  "Expected first attach, Enter, stream deferral, F5, first detach, and Detach click confirmation in order");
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
    const std::string shots = env.shots.empty() ? t.str("") : env.shots;
    Proc first;
    const std::string link = start_producer(first, env);
    const std::string ended_shot = shot_name(env, "home-ended");
    const std::string script = "patience event;page live;click page:home;page landing;wait-file " + t.str("second-ready") +
                               ";key f4;item session:attach present;key enter;page live;"
                               "click page:home;page landing;touch " +
                               t.str("home") + ";wait-file " + t.str("ended") + ";shot " + ended_shot +
                               ";touch " + t.str("shot");
    Proc app;
    REQUIRE(app.start(env.exe,
                      {"--hidden", "--instruments", env.instruments, "--url", link, "--api", "--api-port", "0", "--workspace",
                       t.str("ws")},
                      app_env(env, t, script, shots)));
    if (!has_metal(app)) {
        app.stop();
        app.wait();
        return;
    }
    REQUIRE_MESSAGE(app.read_until("[api] Instruments in a browser"), app.text);
    const json api = json::parse(std::ifstream(t.str("data") + "/api.json"), nullptr, false);
    REQUIRE(api.is_object());
    const uint16_t port = api["port"].get<uint16_t>();
    const std::string token = start_token(app);
    REQUIRE(token.size() >= 22);
    REQUIRE(app_says(app, "[live] attached: attention_train.py (pid " + std::to_string(first.pid) + ")"));

    // Only the second producer writes a stream file. F4 refreshes the list,
    // and Enter replaces the first stream with the selected second stream.
    Proc second;
    start_producer(second, env, t.str("data"));
    const pid_t second_pid = second.pid;   // Proc::wait() forgets it
    std::ofstream(t.str("second-ready")).put('\n');
    REQUIRE_MESSAGE(app_says(app, "[live] attached: attention_train.py (pid " + std::to_string(second_pid) + ")"),
                    app.text);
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
    CHECK(live_entries(port, token).count("live:attn") == 1);
    std::ofstream(t.str("ended")).put('\n');
    script_touches(app, t.str("shot"));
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

TEST_CASE("app live: a second attach that fails leaves the attached stream attached") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("restore");
    fs::create_directories(t.str("data/streams"));
    fs::permissions(t.str("data/streams"), fs::perms::owner_all, fs::perm_options::replace);
    fs::create_directories(t.str("user-instruments"));
    Proc producer;
    const std::string link = start_producer(producer, env);
    const std::string script = "patience event;page live;click page:home;page landing;wait-file " + t.str("r0") +
                               ";key f4;item session:attach present;key enter;touch " + t.str("r1");
    Proc app;
    REQUIRE(app.start(env.exe,
                      {"--hidden", "--instruments", env.instruments, "--url", link, "--api", "--api-port", "0", "--workspace",
                       t.str("ws")},
                      app_env(env, t, script, t.str(""))));
    if (!has_metal(app)) {
        app.stop();
        app.wait();
        return;
    }
    REQUIRE_MESSAGE(app.read_until("[api] Instruments in a browser"), app.text);
    const uint16_t port = json::parse(std::ifstream(t.str("data") + "/api.json"), nullptr, false)["port"].get<uint16_t>();
    const std::string token = start_token(app);
    REQUIRE(eventually(app, [&] { return live_entries(port, token).count("live:attn") == 1; }));
    // A stale row: a stream file of a running process (this test) whose port
    // nobody listens on any more.
    uint16_t dead_port = 0;
    {
        const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        REQUIRE(::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0);
        socklen_t len = sizeof addr;
        ::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len);
        dead_port = ntohs(addr.sin_port);
        ::close(fd);
    }
    char host[256] = {0};
    ::gethostname(host, sizeof host - 1);
    const long now_ms = (long)std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    const std::string stale = t.str("data/streams/" + std::to_string(::getpid()) + ".json");
    {
        std::ofstream f(stale);
        f << json{{"version", 1}, {"pid", ::getpid()}, {"host", host}, {"session", "stale-1"}, {"script", "stale.py"},
                  {"start_unix_ms", now_ms}, {"port", dead_port},
                  {"stream_url", "ws://127.0.0.1:" + std::to_string(dead_port) + "/v3/stream?token=abcdefghijklmnopqrstuvwxyz0123"},
                  {"control", false}, {"views", json::array()}}
                 .dump();
    }
    fs::permissions(stale, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
    std::ofstream(t.str("r0")).put('\n');
    script_touches(app, t.str("r1"));
    CHECK(app_says(app, "attach failed"));
    // The first stream is still attached, and its sources still arrive.
    CHECK(eventually(app, [&] { return live_entries(port, token).count("live:attn") == 1; }));
    fs::remove(stale);
    app.stop();
    CHECK_MESSAGE(app.wait() == 0, app.text);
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
    const std::string shots = env.shots.empty() ? t.str("") : env.shots;
    for (const char* name : {"runs_a", "runs_b", "runs_c"}) {
        std::ofstream f(t.str(std::string(name) + ".csv"));
        f << "step,loss\n";
        for (int i = 0; i < 20; ++i) f << i << "," << 1.0 / (i + 1) << "\n";
    }
    Proc producer;
    const std::string link = start_producer(producer, env);
    const std::string drop_shot = shot_name(env, "live-drop");
    // A drop on the live page; then, with the new blueprint unsaved, a second drop
    // from the live page goes into it; saved, a third drop starts another.
    const std::string script =
        "patience event;page live;drop " + t.str("runs_a.csv") +
        ";page blueprint;pane source table:runs_a;pane source live:attn.entropy;" +
        "shot " + drop_shot + ";touch " + t.str("first") + ";click page:home;page landing;key f5;page live;drop " +
        t.str("runs_b.csv") + ";page blueprint;pane source table:runs_b;touch " + t.str("second") + ";wait-file " +
        t.str("saved") + ";click page:home;page landing;click command:live;page live;drop " + t.str("runs_c.csv") +
        ";page blueprint;pane source table:runs_c;touch " + t.str("third");
    Proc app;
    REQUIRE(app.start(env.exe,
                      {"--hidden", "--instruments", env.instruments, "--url", link, "--api", "--api-port", "0", "--workspace",
                       t.str("ws")},
                      app_env(env, t, script, shots)));
    if (!has_metal(app)) {
        app.stop();
        app.wait();
        return;
    }
    REQUIRE_MESSAGE(app.read_until("[api] Instruments in a browser"), app.text);
    const json api = json::parse(std::ifstream(t.str("data") + "/api.json"), nullptr, false);
    REQUIRE(api.is_object());
    const uint16_t port = api["port"].get<uint16_t>();
    const std::string token = start_token(app);
    REQUIRE(token.size() >= 22);

    script_touches(app, t.str("first"));
    CHECK(app.text.find("drop refused") == std::string::npos);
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
    bool start(const Env& env, const TempDir& t, const std::string& script, const std::string& shots) {
        REQUIRE(app.start(env.exe, {"--hidden", "--instruments", env.instruments, "--api", "--api-port", "0", "--workspace", t.str("ws")},
                          app_env(env, t, script, shots)));
        if (!has_metal(app)) {
            app.stop();
            app.wait();
            return false;
        }
        REQUIRE_MESSAGE(app.read_until("[api] Instruments in a browser"), app.text);
        const json api = json::parse(std::ifstream(t.str("data") + "/api.json"), nullptr, false);
        REQUIRE(api.is_object());
        port = api["port"].get<uint16_t>();
        token = start_token(app);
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

}  // namespace

// New Instrument is the workspace's (F3 on its page): the start screen lists
// projects only. A person names a new instrument in the Save dialog of its
// first save, which shows at every window size: at the suite's 800x500 window
// the builder shows no Properties column (compute_builder_pane_layout drops the
// right column first). The driver waits for the test to see each new
// instrument before it goes on.
TEST_CASE("app save: F3 New Instrument over unsaved changes asks Save changes first; Cancel keeps the blueprint, "
          "Don't Save and Save go on") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("save-new");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    const std::string shots = env.shots.empty() ? t.str("") : env.shots;
    const std::string shot = shot_name(env, "save-changes");
    auto title = [&](SaveApp& app) { return app.blueprint()["json"]["instrument"]["title"]; };
    // The project opens on its empty workspace; F3 makes each new instrument there.
    // From F3 to the builder, every frame holds the empty state or the builder, never a blank area.
    const std::string script = "page landing;wait 60;key enter;page blueprint;key f3;"
                               "hold empty:new-instrument until canvas;wait-file " + t.str("n1") + ";touch " + t.str("a1") +
                               ";key f3;save until;touch " + t.str("a2") + ";shot " + shot + ";save cancel;wait 10;touch " +
                               t.str("a3") + ";wait-file " + t.str("a3go") + ";key f3;save dont-save;wait-file " + t.str("n2") +
                               ";touch " + t.str("a4") + ";wait-file " + t.str("a4go") +
                               ";key f3;save save;dialog Save Instrument;key cmd+a;type Beta;key enter;wait-file " + t.str("n3") +
                               ";touch " + t.str("a5");
    SaveApp a;
    if (!a.start(env, t, script, shots)) return;

    CHECK(eventually(a.app, [&] { return title(a) == "Untitled"; }));
    // The first instrument gets a panel that a new one lacks, so the test tells
    // the two apart after Cancel and after Don't Save.
    ok(a.port, a.token, "panel.create",
       {{"id", "first"}, {"primitive", "text"}, {"options", {{"text", "the first instrument"}}}});
    auto first = [&] { return a.blueprint()["json"].dump().find("the first instrument") != std::string::npos; };
    go_on(t, "n1");
    a.reach(t, "a1");
    CHECK(first());
    CHECK(a.blueprint()["id"].is_null());
    CHECK(a.blueprint()["dirty"] == true);   // a new instrument has no file yet
    // F3 again: the question holds the new blueprint back.
    a.reach(t, "a2");
    CHECK(a.blueprint()["id"].is_null());
    CHECK(title(a) == "Untitled");
    CHECK(app_says(a.app, "[save] Save changes to Untitled? waiting"));
    // Cancel: nothing changed.
    a.reach(t, "a3");
    CHECK(app_says(a.app, "[save] Cancel: new instrument is not done"));
    CHECK(first());   // the same instrument
    CHECK(a.blueprint()["id"].is_null());
    CHECK(title(a) == "Untitled");
    CHECK(a.blueprint()["dirty"] == true);
    go_on(t, "a3go");
    // Don't Save: the new blueprint, and the first one was never written.
    CHECK(app_says(a.app, "[save] Don't Save: Untitled is left unsaved"));
    go_on(t, "n2");
    a.reach(t, "a4");
    CHECK_FALSE(first());   // a new instrument replaced it
    CHECK(title(a) == "Untitled");
    CHECK(a.blueprint()["id"].is_null());
    CHECK_FALSE(fs::exists(t.str("ws/instruments/untitled")));
    go_on(t, "a4go");
    // Save: the Save dialog takes the name Beta and writes beta, then the new blueprint.
    CHECK(eventually(a.app, [&] { return fs::exists(t.str("ws/instruments/beta/beta.blueprint.toml")); }));
    // The file can exist before the Save prompt resumes New Instrument.
    REQUIRE(eventually(a.app, [&] {
        const size_t saved = a.app.text.find("[session] command instrument.save (ui)\n");
        return saved != std::string::npos &&
            a.app.text.find("[session] command blueprint.new (ui)\n", saved) != std::string::npos;
    }));
    go_on(t, "n3");
    a.reach(t, "a5");
    CHECK(title(a) == "Untitled");
    CHECK(a.blueprint()["id"].is_null());
    {
        std::ifstream f(t.str("ws/instruments/beta/beta.blueprint.toml"));
        const std::string saved((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK(saved.find("Beta") != std::string::npos);
    }
    CHECK(fs::exists(fs::path(shots) / (shot + ".png")));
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
    const std::string script = "page landing;wait 60;key enter;page blueprint;key f3;"
                               "hold empty:new-instrument until canvas;wait-file " + t.str("n1") +
                               ";key f3;save until;save save;dialog Save Instrument;key cmd+a;type Kept;key cmd+s;wait 10;"
                               "dialog Save Instrument;key enter;wait-file " + t.str("n2") +
                               ";key f3;save until;touch " + t.str("q1") + ";save cancel;wait 10;close;save until;save dont-save";
    SaveApp a;
    if (!a.start(env, t, script, t.str(""))) return;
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
    a.reach(t, "q1");
    CHECK(eventually(a.app, [&] { return a.count("[save] Save changes to Untitled? waiting") >= 2; }));
    // The close asks, and Don't Save quits.
    CHECK_MESSAGE(script_exit(a.app) == 0, a.app.text);
    CHECK(a.app.text.find("[save] Don't Save: Untitled is left unsaved") != std::string::npos);
}

TEST_CASE("app save: the Save dialog of a first save keeps frames moving while the workspace is locked") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("save-dialog-lock");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    const std::string script = "page landing;wait 60;key enter;page blueprint;key f3;"
                               "hold empty:new-instrument until canvas;worker idle;key cmd+s;dialog Save Instrument;"
                               "key cmd+a;type Locked;touch " + t.str("ready") + ";wait-file " + t.str("held") +
                               ";key enter;touch " + t.str("frame") + ";wait-file " + t.str("release") +
                               ";tab marks locked none;quit";
    SaveApp a;
    if (!a.start(env, t, script, t.str(""))) return;
    a.reach(t, "ready");
    const int fd = ::open(t.str("ws/.caliper-files.lock").c_str(), O_RDWR | O_CREAT, 0600);
    REQUIRE(fd >= 0);
    REQUIRE(::flock(fd, LOCK_EX) == 0);
    go_on(t, "held");
    a.reach(t, "frame");
    CHECK_FALSE(fs::exists(t.str("ws/instruments/locked/locked.blueprint.toml")));
    ::flock(fd, LOCK_UN);
    ::close(fd);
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
    const std::string script = "page landing;wait 60;key enter;page blueprint;key f3;"
                               "hold empty:new-instrument until canvas;key f3;save until;touch " + t.str("question") +
                               ";wait-file " + t.str("replaced") + ";save " + answer;
    SaveApp a;
    if (!a.start(env, t, script, t.str(""))) return;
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
    const std::string script = "page landing;wait 60;key enter;page blueprint;key f3;"
                               "hold empty:new-instrument until canvas;wait-file " + t.str("n1") +
                               ";key f3;save until;save save;dialog Save Instrument;key cmd+a;type Mine;touch " +
                               t.str("d1") + ";wait-file " + t.str("d1go") + ";wait 30;touch " + t.str("d2");
    SaveApp a;
    if (!a.start(env, t, script, t.str(""))) return;
    auto title = [&](SaveApp& app) { return app.blueprint()["json"]["instrument"]["title"]; };
    CHECK(eventually(a.app, [&] { return title(a) == "Untitled"; }));
    go_on(t, "n1");
    a.reach(t, "d1");
    ok(a.port, a.token, "blueprint.new", {{"title", "Other"}});
    go_on(t, "d1go");
    a.reach(t, "d2");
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
    const std::string shots = env.shots.empty() ? t.str("") : env.shots;
    const std::string home = "click page:home;page landing;";
    const std::string script = "patience event;wait-file " + t.str("b0") + ";page blueprint;click tab:two;save until;touch " +
                               t.str("b1") + ";save save;page blueprint;tab two;touch " + t.str("b2") + ";wait-file " +
                               t.str("b2go") + ";" + home + "key enter;page blueprint;tab two;touch " + t.str("b3");
    SaveApp a;
    if (!a.start(env, t, script, shots)) return;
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
    if (!first.start(env, t, "page landing", t.str(""))) return;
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
    // The start screen lists projects only: Enter opens the project on the
    // instrument its session had open, whose tab says it is unsaved.
    const std::string script = "page landing;setup dismiss;wait-file " +
        t.str("open") + ";key enter;page blueprint;tab marks board unsaved;click panel:heads;click bar:build;touch " + t.str("opened") +
        ";wait-file " + t.str("undo") + ";key cmd+z;touch " + t.str("undone");
    if (!resumed.start(env, t, script, t.str(""))) return;
    auto history = [&] { return ok(resumed.port, resumed.token, "history.list"); };
    REQUIRE(history() == stacks);
    go_on(t, "open");
    resumed.reach(t, "opened");
    REQUIRE(resumed.blueprint() == edited);
    REQUIRE(history() == stacks);
    auto step = [&](const char* direction) { ok(resumed.port, resumed.token, direction); };
    go_on(t, "undo");
    resumed.reach(t, "undone");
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
    const std::string shots = env.shots.empty() ? t.str("") : env.shots;
    const std::string script = "wait-file " + t.str("c0") + ";close;save until;touch " + t.str("c1") +
                               ";save cancel;wait 30;touch " + t.str("c2") + ";wait-file " + t.str("c2go") +
                               ";close;save dont-save";
    SaveApp a;
    if (!a.start(env, t, script, shots)) return;
    ok(a.port, a.token, "blueprint.new", {{"title", "Draft"}});
    go_on(t, "c0");
    a.reach(t, "c1");
    CHECK_FALSE(a.app.exited());   // still running: the question holds the close back
    CHECK(app_says(a.app, "[save] Save changes to Draft? waiting"));
    a.reach(t, "c2");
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
    const std::string script = "wait-file " + t.str("c0") + ";worker busy;close;save until;touch " + t.str("c1") +
                               ";worker idle;save cancel;touch " + t.str("c3");
    SaveApp a;
    if (!a.start(env, t, script, t.str(""))) return;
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
    a.reach(t, "c3");
    CHECK_FALSE(a.app.exited());   // Cancel: it runs on
    CHECK(a.blueprint()["id"].is_null());
    CHECK(a.blueprint()["json"]["instrument"]["title"] == "Draft");
    a.app.stop();
    CHECK_MESSAGE(a.app.wait() == 0, a.app.text);
}

TEST_CASE("app launch: an outside agent's launch of a dashboard over unsaved changes waits on an approval card; "
          "over a saved blueprint, and with the person's own token, it opens at once") {
    const Env env = test_env();
    if (!env.ok) return;
    TempDir t("launch-mcp");
    fs::create_directories(t.str("data"));
    fs::create_directories(t.str("user-instruments"));
    const std::string decisions = t.str("decisions");
    std::ofstream(decisions).flush();
    SaveApp a;
    {
        std::vector<std::string> e = app_env(env, t, "wait 1", t.str(""));
        e.push_back(std::string(caliper_env::kTestApprovals) + "=" + decisions);
        REQUIRE(a.app.start(env.exe,
                            {"--hidden", "--instruments", env.instruments, "--api", "--api-port", "0", "--workspace", t.str("ws")},
                            e));
        if (!has_metal(a.app)) {
            a.app.stop();
            a.app.wait();
            return;
        }
        REQUIRE_MESSAGE(a.app.read_until("[api] Instruments in a browser"), a.app.text);
        const json api = json::parse(std::ifstream(t.str("data") + "/api.json"), nullptr, false);
        REQUIRE(api.is_object());
        a.port = api["port"].get<uint16_t>();
        a.token = start_token(a.app);
        REQUIRE(a.token.size() >= 22);
    }
    // The API file's token is an outside agent's, origin mcp.
    const json api = json::parse(std::ifstream(t.str("data") + "/api.json"), nullptr, false);
    const std::string mcp = api["token"].get<std::string>();
    REQUIRE(mcp != a.token);
    ok(a.port, a.token, "blueprint.new", {{"title", "One"}});
    ok(a.port, a.token, "instrument.save");
    ok(a.port, a.token, "blueprint.new", {{"title", "Two"}});
    ok(a.port, a.token, "instrument.save");
    REQUIRE(lists(a, "local.one"));
    REQUIRE(lists(a, "local.two"));
    CHECK(ok(a.port, a.token, "instrument.open", {{"id", "one"}})["title"] == "One");
    CHECK(a.blueprint()["dirty"] == false);
    auto cards = [&](const std::string& origin) { return a.count("instrument.open (" + origin + ") waiting"); };

    // Over a saved blueprint: an agent's launch opens at once, with no card.
    REQUIRE(launch_v0(a.port, mcp, "local.two").status == 200);
    CHECK(eventually(a.app, [&] { return a.blueprint()["id"] == "two"; }));
    CHECK(cards("mcp") == 0);

    // Over unsaved changes: held on a card, and nothing changes until it is
    // approved.
    retitle(a, "Two", "Two edited");
    REQUIRE(launch_v0(a.port, mcp, "local.one").status == 200);
    REQUIRE_MESSAGE(eventually(a.app, [&] { return cards("mcp") == 1; }), a.app.text);
    CHECK(a.blueprint()["id"] == "two");
    CHECK(a.blueprint()["dirty"] == true);
    std::ofstream(decisions, std::ios::app) << "approve instrument.open mcp\n";
    CHECK(eventually(a.app, [&] { return a.blueprint()["id"] == "one"; }));

    // The same through the command layer's app.launch (caliper-mcp's way),
    // denied this time: the open blueprint stays, unsaved.
    retitle(a, "One", "One edited");
    {
        const Http r = http(a.port, "POST", "/v0/commands/app.launch", mcp, json{{"id", "local.two"}}.dump());
        REQUIRE(r.status == 200);
        CHECK_MESSAGE(json::parse(r.body)["ok"] == true, r.body);
    }
    REQUIRE_MESSAGE(eventually(a.app, [&] { return cards("mcp") == 2; }), a.app.text);
    std::ofstream(decisions, std::ios::app) << "deny instrument.open mcp\n";
    CHECK(eventually(a.app, [&] { return a.app.text.find("instrument.open (mcp) denied") != std::string::npos; }));
    CHECK(a.blueprint()["id"] == "one");
    CHECK(a.blueprint()["dirty"] == true);

    // The person's own token (origin api, not under review): at once, as
    // the design says, and ⌘Z would bring the unsaved blueprint back.
    REQUIRE(launch_v0(a.port, a.token, "local.two").status == 200);
    CHECK(eventually(a.app, [&] { return a.blueprint()["id"] == "two"; }));
    CHECK(cards("api") == 0);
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
        std::vector<std::string> e = app_env(env, t, "wait 1", t.str(""));
        e.push_back(std::string(caliper_env::kTestApprovals) + "=" + decisions);
        REQUIRE(a.app.start(env.exe,
                            {"--hidden", "--instruments", env.instruments, "--api", "--api-port", "0", "--workspace", t.str("ws")},
                            e));
        if (!has_metal(a.app)) {
            a.app.stop();
            a.app.wait();
            return;
        }
        REQUIRE_MESSAGE(a.app.read_until("[api] Instruments in a browser"), a.app.text);
        a.port = json::parse(std::ifstream(t.str("data") + "/api.json"), nullptr, false)["port"].get<uint16_t>();
        a.token = start_token(a.app);
        REQUIRE(a.token.size() >= 22);
    }
    const caliper_test::McpConnection connection(
        a.port, json::parse(std::ifstream(t.str("data") + "/api.json"), nullptr, false)["token"].get<std::string>());
    const std::string& mcp = connection.token();
    ok(a.port, a.token, "blueprint.new", {{"title", "One"}});
    ok(a.port, a.token, "instrument.save");
    ok(a.port, a.token, "blueprint.new", {{"title", "Two"}});
    ok(a.port, a.token, "instrument.save");
    REQUIRE(lists(a, "local.one"));
    REQUIRE(lists(a, "local.two"));
    CHECK(ok(a.port, a.token, "instrument.open", {{"id", "one"}})["title"] == "One");

    // Not held (a saved blueprint): the answer is as before.
    {
        const Http r = launch_v0(a.port, mcp, "local.two");
        REQUIRE(r.status == 200);
        const json j = json::parse(r.body);
        CHECK(j["status"] == "ACTIVE");
        CHECK_FALSE(j.contains("note"));
    }
    CHECK(eventually(a.app, [&] { return a.blueprint()["id"] == "two"; }));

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
    REQUIRE_MESSAGE(eventually(a.app, [&] { return !(id = waiting_card(a.app, "instrument.open", "mcp")).empty(); }),
                    a.app.text);
    {
        const Http r = http(a.port, "GET", "/v0/approvals/" + id, a.token);
        REQUIRE(r.status == 200);
        const json j = json::parse(r.body);
        CHECK(j["state"] == "pending");
        CHECK(j["name"] == "instrument.open");
        CHECK(j["origin"] == "mcp");
    }
    CHECK(a.blueprint()["id"] == "two");
    std::ofstream(decisions, std::ios::app) << "approve instrument.open mcp\n";
    CHECK(eventually(a.app, [&] { return a.blueprint()["id"] == "one"; }));
    const auto approval_reply = [&](const std::string& approval) {
        // The launch came from the MCP client. Only that caller can read its result over HTTP.
        const auto reply = http(a.port, "POST", "/v0/commands/approval.result", mcp,
                                json{{"approval", approval}}.dump());
        REQUIRE(reply.status == 200);
        return json::parse(reply.body).at("result").at("response");
    };
    CHECK(approval_reply(id).at("ok") == true);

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
    auto cursor = approvals({{"snapshot", true}}).at("cursor");
    std::ofstream(decisions, std::ios::app) << "deny instrument.open mcp\n";
    bool denied = false;
    while (!denied) {
        const auto page = approvals({{"cursor", cursor}, {"follow", true}});
        cursor = page.at("cursor");
        for (const auto& event : page.at("events"))
            if (event.at("approval") == id2) {
                REQUIRE(event.at("state") == "denied");
                denied = true;
            }
    }
    CHECK(approval_reply(id2).at("ok") == false);
    CHECK(a.blueprint()["id"] == "one");
    CHECK(a.blueprint()["dirty"] == true);

    // The person's own token is not reviewed: as before.
    {
        const Http r = launch_v0(a.port, a.token, "local.two");
        REQUIRE(r.status == 200);
        CHECK(json::parse(r.body)["status"] == "ACTIVE");
    }
    CHECK(eventually(a.app, [&] { return a.blueprint()["id"] == "two"; }));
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
        if (!first.start(env, t, "wait 1", t.str(""))) return;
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
    std::vector<std::string> e = app_env(env, t, "wait 1", t.str(""));
    e.push_back(std::string(caliper_env::kCommandScript) + "=" + script);
    e.push_back(std::string(caliper_env::kTestApprovals) + "=" + decisions);
    REQUIRE(app.start(env.exe, {"--hidden", "--instruments", env.instruments, "--api", "--api-port", "0", "--workspace", t.str("ws")},
                      e));
    REQUIRE_MESSAGE(app.read_until("[api] Instruments in a browser"), app.text);
    const json api = json::parse(std::ifstream(t.str("data") + "/api.json"), nullptr, false);
    REQUIRE(api.is_object());
    const uint16_t port = api["port"].get<uint16_t>();
    const std::string token = start_token(app);
    REQUIRE_MESSAGE(app_says(app, "instrument.open (agent) waiting"), app.text);
    CHECK(ok(port, token, "blueprint.get")["id"].is_null());
    CHECK(ok(port, token, "blueprint.get")["json"]["instrument"]["title"] == "Draft");
    std::ofstream(decisions, std::ios::app) << "approve instrument.open agent\n";
    CHECK(eventually(app, [&] { return ok(port, token, "blueprint.get")["id"] == "one"; }));
    app.stop();
    CHECK_MESSAGE(app.wait() == 0, app.text);
}

TEST_CASE("app live: attention entropy per layer, from a live stream, on the blueprint page while it trains") {
    const char* exe = std::getenv(caliper_env::kTestCaliperExe);
    const char* producer_exe = std::getenv(caliper_env::kTestProducerExe);
    const char* instruments = std::getenv(caliper_env::kTestInstruments);
    if (!exe || !*exe || !producer_exe || !*producer_exe || !instruments || !*instruments) {
        MESSAGE(caliper_env::kTestCaliperExe << ", " << caliper_env::kTestProducerExe << " or "
                << caliper_env::kTestInstruments << " is not set: run the ctest entry caliper_app_live_entropy");
        return;
    }
    const char* window = std::getenv(caliper_env::kTestWindow);
    const char* shots = std::getenv(caliper_env::kTestShots);
    TempDir t("app");
    const std::string ws = t.str("ws");
    const std::string data = t.str("data");
    fs::create_directories(t.str("user-instruments"));

    // The training script's stand-in: 6 layers of 8 heads over 64 tokens.
    Proc producer;
    REQUIRE(producer.start(producer_exe, {"--layers", "6", "--heads", "8", "--tokens", "64", "--hz", "8"}, {}));
    REQUIRE_MESSAGE(producer.read_until("[producer] hub "), producer.text);
    REQUIRE(producer.read_until("\n"));
    const size_t at = producer.text.find("[producer] hub ") + std::string("[producer] hub ").size();
    const std::string link = producer.text.substr(at, producer.text.find('\n', at) - at);

    Proc app;
    REQUIRE(app.start(exe,
                      {"--hidden", "--instruments", instruments, "--url", link, "--api", "--api-port", "0", "--workspace", ws},
                      {std::string(caliper_env::kDataDir) + "=" + data,
                       std::string(caliper_env::kUserInstrumentsDir) + "=" + t.str("user-instruments"),
                       std::string(caliper_env::kWindowSize) + "=" + (window && *window ? window : "800x500")}));
    REQUIRE_MESSAGE(app.read_until("[api] Caliper API on "), app.text);
    REQUIRE_MESSAGE(app.read_until("[api] Instruments in a browser"), app.text);   // after the start line
    if (app.text.find("[renderer] metal") == std::string::npos) {
        MESSAGE("caliper --hidden: run skipped: no GPU (no Metal device)");
        app.stop();
        app.wait();
        producer.stop();
        producer.wait();
        return;
    }
    const json api = json::parse(std::ifstream(data + "/api.json"), nullptr, false);
    REQUIRE(api.is_object());
    const uint16_t port = api["port"].get<uint16_t>();
    // The test builds the blueprint as the person's own scripting would, with the
    // token of the app's start line, whose commands are not reviewed; the API
    // file's token is an outside agent's (mcp), whose edits wait for review.
    std::string token;
    {
        const std::string mark = "with the session token ";
        const size_t at = app.text.find(mark);
        REQUIRE(at != std::string::npos);
        size_t e = at + mark.size();
        while (e < app.text.size() && (std::isalnum((unsigned char)app.text[e]) || app.text[e] == '_' || app.text[e] == '-')) ++e;
        token = app.text.substr(at + mark.size(), e - at - mark.size());
    }
    REQUIRE(token.size() >= 22);
    CHECK(token != api["token"].get<std::string>());

    // The live sources reach the catalog with their shapes, and with a rate
    // once a few snapshots have arrived.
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
    INFO(producer.text);
    REQUIRE(live.count("live:attn") == 1);
    REQUIRE(live.count("live:attn.entropy") == 1);
    REQUIRE(live.count("live:entropy.l0") == 1);
    // The head-mean attention, one cell per layer, and the entropy per head.
    CHECK(live["live:attn"]["shape"] == json::array({6, 64, 64}));
    CHECK(live["live:attn.entropy"]["shape"] == json::array({6, 8}));
    // A rate exists once snapshots arrived; its value follows the producer's speed.
    CHECK(live["live:attn"]["rate_hz"].get<double>() > 0.0);
    CHECK(live["live:attn"]["wire"] == true);

    // The blueprint, through commands: the entropy by layer and head, the entropy
    // of each layer's head-mean attention computed by the blueprint's transforms,
    // and each layer's mean entropy over the steps.
    ok(port, token, "blueprint.new", {{"title", "Attention entropy"}});
    ok(port, token, "source.add", {{"id", "entropy"}, {"catalog", "live:attn.entropy"}});
    ok(port, token, "source.add", {{"id", "attn"}, {"catalog", "live:attn"}});
    ok(port, token, "source.add",
       {{"id", "layer_entropy"},
        {"from", "attn"},
        {"transform",
         {{{"op", "reduce"}, {"axis", -1}, {"fn", "entropy"}}, {{"op", "reduce"}, {"axis", -1}, {"fn", "mean"}}}}});
    json history = json::array();
    for (int l = 0; l < 6; ++l) {
        const std::string id = "layer" + std::to_string(l);
        ok(port, token, "source.add", {{"id", id}, {"catalog", "live:entropy.l" + std::to_string(l)}});
        history.push_back(id);
    }
    ok(port, token, "panel.create",
       {{"id", "heads"}, {"primitive", "heatmap"}, {"title", "Attention entropy by layer and head"},
        {"bind", {{"values", "entropy"}}}, {"options", {{"x_label", "Head"}, {"y_label", "Layer"}}}});
    ok(port, token, "panel.create",
       {{"id", "layers"}, {"primitive", "series"}, {"title", "Entropy of the head-mean attention by layer"},
        {"bind", {{"y", "layer_entropy"}}}, {"options", {{"x_label", "Layer"}}}});
    ok(port, token, "panel.create",
       {{"id", "steps"}, {"primitive", "series"}, {"title", "Mean entropy per layer by step"},
        {"bind", {{"y", history}}}, {"options", {{"x_label", "Step"}}}});
    ok(port, token, "layout.set",
       {{"layout",
         {{"root", "main"},
          {"nodes",
           {{{"id", "main"}, {"split", "vertical"}, {"ratio", 0.6}, {"children", {"top", "steps"}}},
            {{"id", "top"}, {"split", "horizontal"}, {"ratio", 0.5}, {"children", {"heads", "layers"}}}}}}}});
    ok(port, token, "instrument.save");
    CHECK(ok(port, token, "instrument.open", {{"id", "attention-entropy"}})["title"] == "Attention entropy");

    // While it trains: two captures and two renders of the heatmap a moment
    // apart differ, and the source's newest snapshot moves on.
    // The first snapshot has arrived when the source has an update time. The wait ends with a
    // failure when the app or the producer ended.
    const auto updated_at = [&] {
        return ok(port, token, "catalog.describe", {{"id", "live:attn.entropy"}})["entry"].value("updated_at", std::string());
    };
    const auto wait_updated = [&](const std::function<bool(const std::string&)>& wanted) {
        for (;;) {
            if (wanted(updated_at())) return true;
            if (app.eof || app.exited() || producer.eof || producer.exited()) return false;
            app.read_some(50);
            producer.read_some(0);
        }
    };
    REQUIRE_MESSAGE(wait_updated([](const std::string& u) { return !u.empty(); }), (app.text + producer.text));
    const Image a = decode(ok(port, token, "capture.frame"));
    const Image heads_a = decode(ok(port, token, "panel.render", {{"id", "heads"}, {"width", 480}, {"height", 320}}));
    const std::string updated_a = updated_at();
    // The stream moved on when the update time differs from the first capture's.
    REQUIRE_MESSAGE(wait_updated([&](const std::string& u) { return u != updated_a; }), (app.text + producer.text));
    const Image b = decode(ok(port, token, "capture.frame"));
    const Image heads_b = decode(ok(port, token, "panel.render", {{"id", "heads"}, {"width", 480}, {"height", 320}}));
    const std::string updated_b = ok(port, token, "catalog.describe", {{"id", "live:attn.entropy"}})["entry"]
                                      .value("updated_at", std::string());
    CHECK(a.colours() > 16);
    CHECK(b.colours() > 16);
    CHECK(a.w == b.w);
    CHECK(a.px != b.px);
    CHECK(heads_a.colours() > 16);
    CHECK(heads_a.px != heads_b.px);
    CHECK_FALSE(updated_a.empty());
    CHECK(updated_a != updated_b);
    // The derived source resolves on the live data: one value per layer.
    const json layers_render = ok(port, token, "panel.render", {{"id", "layers"}});
    CHECK(layers_render["width"] == 800);
    if (shots && *shots) {
        std::ofstream(fs::path(shots) / "live-entropy-a.png", std::ios::binary) << a.png;
        std::ofstream(fs::path(shots) / "live-entropy-b.png", std::ios::binary) << b.png;
    }

    // Launching another instrument keeps the stream attached: only Detach on the
    // live page ends it. The catalog keeps the live sources, which keep
    // arriving, and the blueprint opened again draws live data.
    const auto launched = ok(port, token, "app.launch", {{"id", "ai.caliperapp.hello-world"}});
    CHECK((launched["status"] == "ACTIVE" || launched["status"] == "PENDING"));
    CHECK(eventually(app, [&] {
        const auto instruments = ok(port, token, "app.instruments")["instruments"];
        return std::any_of(instruments.begin(), instruments.end(), [](const auto& entry) {
            return entry["id"] == "ai.caliperapp.hello-world" && entry["status"] == "ACTIVE";
        });
    }));
    CHECK(eventually(app, [&] {
        const auto e = live_entries(port, token);
        return e.count("live:attn.entropy") && e.at("live:attn.entropy").value("updated_at", std::string()) != updated_b;
    }));
    CHECK(app.text.find("[live] detached") == std::string::npos);
    CHECK(ok(port, token, "instrument.open", {{"id", "attention-entropy"}})["title"] == "Attention entropy");
    const Image again = decode(ok(port, token, "panel.render", {{"id", "heads"}, {"width", 480}, {"height", 320}}));
    CHECK(again.colours() > 16);
    const Image page = decode(ok(port, token, "capture.frame"));
    CHECK(page.colours() > 1);

    // Quitting while attached detaches on the way out.
    app.stop();
    CHECK_MESSAGE(app.wait() == 0, app.text);
    CHECK(app.text.find("[live] detached") != std::string::npos);
    CHECK(app.text.find("[session] command instrument.open (api)") != std::string::npos);
    producer.stop();
    CHECK(producer.wait() == 0);
}
