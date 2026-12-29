// Browser access, workspace changes and API commands during draw.
// The app suite runs Caliper with a hidden window. The opener tests run in process.
#include "protocol/env_gen.h"
#include "blueprint_test_workspace.h"
#include "support/api_start.h"
#include "support/blueprint_app.h"
#include "support/gpu_skip.h"

#include "agent/mcp/app_client.h"
#include "app/builder/demo_files.h"
#include "core/workspace/workspace_files.h"
#include "browser_fixture.h"
#include "app/platform/open_url.h"

#include <core/platform/subprocess.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace blueprint_test;
using nlohmann::json;

namespace {

// One HTTP request to 127.0.0.1:<port>; the status and the body, 0 when
// nothing answered.
struct Answer {
    int status = 0;
    std::string body;
};
Answer http(int port, const std::string& method, const std::string& target, const std::string& extra = {},
            const std::string& body = {}) {
    Answer a;
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return a;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    timeval tv{10, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    if (::connect(fd, (sockaddr*)&addr, sizeof addr) != 0) {
        ::close(fd);
        return a;
    }
    const std::string req = method + " " + target + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
                            "\r\nConnection: close\r\n" + extra + "\r\n" + body;
    (void)::send(fd, req.data(), req.size(), 0);
    std::string raw;
    char buf[65536];
    for (;;) {
        const ssize_t n = ::recv(fd, buf, sizeof buf, 0);
        if (n <= 0) break;
        raw.append(buf, (size_t)n);
    }
    ::close(fd);
    const size_t end = raw.find("\r\n\r\n");
    if (raw.size() < 12 || end == std::string::npos) return a;
    a.status = std::atoi(raw.substr(9, 3).c_str());
    a.body = raw.substr(end + 4);
    return a;
}

// A workspace with a saved dashboard, run42-dashboard, of one series panel
// over a CSV table, built by a command script that opens it at the start.
void saved_dashboard(const std::string& root) {
    std::filesystem::create_directories(root + "/ws/data");
    {
        std::ofstream csv(root + "/ws/data/run42_metrics.csv");
        csv << "step,loss,accuracy\n";
        for (int i = 0; i < 100; ++i) csv << i << "," << 2.0 / (1 + i) << "," << i / 100.0 << "\n";
    }
    std::ofstream f(root + "/build.jsonl");
    f << R"({"name":"data.import","args":{"paths":["data/run42_metrics.csv"],"run":true}})" << "\n"
      << R"({"name":"blueprint.new","args":{"title":"Run 42"}})" << "\n"
      << R"({"name":"source.add","args":{"id":"metrics","catalog":"table:run42_metrics"}})" << "\n"
      << R"({"name":"panel.create","args":{"id":"curves","primitive":"series","bind":{"x":"metrics.step","y":["metrics.loss"]}}})"
      << "\n"
      << R"({"name":"instrument.save","args":{"id":"run42-dashboard","overwrite":true}})" << "\n"
      << R"({"name":"instrument.open","args":{"id":"run42-dashboard"}})" << "\n";
}

// One run of the hidden app on root/ws, with root/data and root/apps, the
// switch every sidecar needs, and `env` and `args` added.
caliper_builder::acp::SpawnOptions app_options(const std::string& exe, const std::string& root, const std::string& script,
                                        const std::vector<caliper_builder::acp::EnvVar>& env = {},
                                        const std::vector<std::string>& args = {}) {
    caliper_builder::acp::SpawnOptions o;
    o.argv = {exe, "--hidden", "--workspace", root + "/ws"};
    o.argv.insert(o.argv.end(), args.begin(), args.end());
    o.env = {{caliper_env::kDataDir, root + "/data"},
             {caliper_env::kUserInstrumentsDir, root + "/apps"},
             // The full page bar exposes Open in Browser outside the Actions menu.
             {caliper_env::kWindowSize, "1440x900"},
             {caliper_env::kAgentOffline, "1"},
             {caliper_env::kWebDir, views_dir(root)},
             {caliper_env::kTestBlueprintUi, script}};
    o.env.insert(o.env.end(), env.begin(), env.end());
    o.env_remove = {caliper_env::kApi, caliper_env::kTestOpenUrl, caliper_env::kExitAfter};
    return o;
}

caliper_builder::acp::RunResult run_app(const std::string& exe, const std::string& root, const std::string& script,
                                       const std::vector<caliper_builder::acp::EnvVar>& env = {},
                                       const std::vector<std::string>& args = {}) {
    const auto o = app_options(exe, root, script, env, args);
    return caliper_test::BlueprintApp(o).finish();
}

std::string app_root(const std::string& name) {
    const std::string root = fresh_dir(name);
    for (const auto& d : {root + "/data", root + "/apps", root + "/ws"})
        std::filesystem::create_directories(d);
    return root;
}

}  // namespace

// The browser gets each link that the API issues, unchanged and one time. An
// app that plays sound (CALIPER_AUDIO=1) says so in the link, which the page reads.
TEST_CASE("builder app: Open in browser hands the browser the link that the API issues, with sound off and on") {
    struct AudioEnv {
        std::optional<std::string> before;
        AudioEnv() {
            if (const char* v = std::getenv(caliper_env::kAudio)) before = v;
        }
        ~AudioEnv() {
            if (before) ::setenv(caliper_env::kAudio, before->c_str(), 1);
            else ::unsetenv(caliper_env::kAudio);
        }
    } restore;
    const ViewsEnv views(fresh_dir("builder-app-link-views"));
    caliper_host::AppApi api;
    start_api(api, "builder-app-link");
    for (const bool sound : {false, true}) {
        CAPTURE(sound);
        ::setenv(caliper_env::kAudio, sound ? "1" : "0", 1);
        std::string why;
        const auto link = api.browser_link("training-run", &why);
        REQUIRE_MESSAGE(link.has_value(), why);
        g_opened.clear();
        caliper_host::set_url_opener(record_link);
        const bool opened = caliper_host::open_in_default_browser(*link, &why);
        caliper_host::set_url_opener(nullptr);
        CHECK_MESSAGE(opened, why);
        REQUIRE(g_opened == std::vector<std::string>{link->url()});
        const std::string& url = g_opened.front();
        CHECK(query_value(url, "instrument") == "training-run");
        CHECK(query_value(url, "audio") == (sound ? "1" : ""));
        // The issued link opens the page of this API.
        const std::string base = "http://127.0.0.1:";
        REQUIRE(url.rfind(base, 0) == 0);
        const size_t path = url.find('/', base.size());
        REQUIRE(path != std::string::npos);
        CHECK(http(std::atoi(url.c_str() + base.size()), "GET", url.substr(path)).status == 200);
    }
}

// Only AppApi::browser_link() makes a link that the opener takes, and it makes
// none without a running API or for a name that is not a workspace's instrument
// id: a lower-case letter, then lower-case letters, digits, _ or -, 64 at most;
// never . or ..
TEST_CASE("builder app: only the API makes a link for the browser, and only for an instrument id") {
    using caliper_host::BrowserLink;
    static_assert(!std::is_default_constructible_v<BrowserLink>);
    static_assert(!std::is_constructible_v<BrowserLink, std::string>);
    static_assert(!std::is_constructible_v<BrowserLink, uint16_t, std::string, std::string, bool>);
    const ViewsEnv views(fresh_dir("builder-app-link-ids-views"));
    caliper_host::AppApi api;
    std::string why;
    CHECK_FALSE(api.browser_link("training-run", &why).has_value());
    CHECK(why == "Caliper API is not running");
    start_api(api, "builder-app-link-ids");
    for (const std::string& good : {std::string("training-run"), std::string("a_1"), std::string(64, 'a')})
        CHECK_MESSAGE(api.browser_link(good, &why).has_value(), good);
    const std::vector<std::string> bad_ids = {".", "..", "", "Run", "1run", "-run", "run.42", "run/42", "x;rm", "a b",
                                              "run&audio=1", std::string(65, 'a')};
    for (const std::string& bad : bad_ids) {
        why.clear();
        CHECK_FALSE_MESSAGE(api.browser_link(bad, &why).has_value(), bad);
        CHECK_MESSAGE(why == "the instrument's id cannot be a link", bad);
    }
}

const std::string kNoViews =
    "the app found no WebAssembly views. Run python3 tools/package/build_wasm.py, then build the app again";

// The page of a build without the WebAssembly views draws no instrument, and it cannot tell why.
TEST_CASE("builder app: Open in browser names the build command when the app finds no WebAssembly views") {
    const std::string root = fresh_dir("builder-app-no-views");
    const caliper_test::ScopedEnv empty_folder(caliper_env::kWebDir, root.c_str());
    std::string why;
    CHECK_FALSE(caliper_host::AppApi::viewer_link_possible("training-run", &why));
    CHECK(why == kNoViews);
    const ViewsEnv views(root);
    CHECK(caliper_host::AppApi::viewer_link_possible("training-run", &why));
}

// A failed write of the API file does not stop the API, thus an absent file is no proof that no API runs.
TEST_CASE("builder app: Caliper MCP names both causes of an absent API file while the API runs without its file") {
    namespace fs = std::filesystem;
    const fs::path root = fresh_dir("builder-app-no-api-file");
    // No file can have a name in a link without a target. This also holds for the root user.
    fs::create_directory_symlink(root / "absent", root / "data");
    const std::string file = (root / "data" / "api.json").string();
    caliper_host::AppApi api;
    const std::string warning = "[api] cannot write " + file + "; outside agents cannot find the API\n";
    CHECK(start_api_in(api, (root / "data").string()).rfind(warning, 0) == 0);
    CHECK(api.running());
    const auto refusal = [](const std::string& api_file) {
        caliper_builder::mcp::AppClientOptions options;
        options.api_file = api_file;
        return caliper_builder::mcp::AppClient(options, {}).post("app.info", json::object()).error;
    };
    const auto absent = refusal(file);
    CHECK(absent.code == "mcp.no_api_file");
    CHECK(absent.where == file);
    CHECK(absent.message ==
          "No file exists at the path of the API file, " + file + ". Caliper API does not run, or it runs and could not "
          "write the file. If it does not run, start the app with --api. If it runs, make the app-data folder writable or "
          "select another folder with CALIPER_DATA_DIR, then start the app again. The program that reads the "
          "file needs the same CALIPER_DATA_DIR.");

    // A path that cannot be read is not an absent file.
    const std::string loop = (root / "loop.json").string();
    fs::create_symlink(loop, loop);
    CHECK(refusal(loop).code == "mcp.bad_api_file");
}

// The browser's opener is started with the standard descriptors only: a
// descriptor of the app that is not marked close-on-exec, such as a listening
// socket's, never reaches it or the browser it starts.
TEST_CASE("builder app: the browser's opener gets only the standard descriptors") {
    const std::string root = fresh_dir("builder-app-opener");
    const std::string out = root + "/fds";
    // The writer closes the private FIFO after the complete listing.
    REQUIRE(::mkfifo(out.c_str(), S_IRUSR | S_IWUSR) == 0);
    int p[2];
    REQUIRE(::pipe(p) == 0);
    // Leave space for the standard descriptors and the one ls opens for /dev/fd.
    // F_DUPFD clears close-on-exec and never replaces another test's descriptor.
    const int reader = ::fcntl(p[0], F_DUPFD, STDERR_FILENO + 2);
    const int writer = ::fcntl(p[1], F_DUPFD, STDERR_FILENO + 2);
    ::close(p[0]);
    ::close(p[1]);
    std::string why;
    const bool started = caliper_host::spawn_detached({"/bin/sh", "-c", R"(exec /bin/ls -1 /dev/fd > "$1")", "opener", out}, &why);
    if (reader >= 0) ::close(reader);
    if (writer >= 0) ::close(writer);
    REQUIRE_MESSAGE(started, why);
    std::ifstream listing(out);
    std::vector<int> fds;
    for (int fd; listing >> fd;) fds.push_back(fd);
    REQUIRE(reader >= 0);
    REQUIRE(writer >= 0);
    CHECK(std::find(fds.begin(), fds.end(), reader) == fds.end());
    CHECK(std::find(fds.begin(), fds.end(), writer) == fds.end());
    for (int fd : {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO})
        CHECK(std::find(fds.begin(), fds.end(), fd) != fds.end());
}

TEST_CASE("builder app: Cancel leaves the proposed project off disk and out of recent projects" *
          doctest::test_suite("app")) {
    const char* exe = caliper_test::app_executable();
    if (!exe) return;
    const std::string root = app_root("recent-projects");
    const auto run = run_app(exe, root,
        "setup dismiss; page landing; landing recent ws:OPEN; key enter; page blueprint; "
        "press empty:new-instrument; item canvas present; press page:home; page landing; "
        "press button:new-project; press new-project:name; type delta; press new-project:location; type " + root +
        "; press new-project:create; save cancel; page landing; quit");
    INFO(run.err);
    REQUIRE(run.error.ok());
    if (!caliper_test::app_renderer_ready(run.err, run.status.code)) return;
    REQUIRE(run.status.success());
    CHECK(run.err.find("[ui] done") != std::string::npos);
    CHECK(run.err.find("[save] Cancel: open delta is not done") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(root + "/delta"));
    const auto recent = json::parse(read_text(root + "/data/recent-projects.json"));
    const auto& projects = recent.at("projects");
    REQUIRE(projects.size() == 1);
    CHECK(projects.at(0).at("path") == root + "/ws");
}

TEST_CASE("builder app: a workspace scan leaves edits available for undo and Save as Copy" * doctest::test_suite("app")) {
    const char* exe = caliper_test::app_executable();
    if (!exe) return;
    const std::string root = app_root("save-under-lock");
    caliper_host::BuiltInDemo demo;
    demo.id = "sample";
    demo.source_dir = root + "/source";
    const std::string folder = demo.source_dir + "/instruments/meter";
    std::filesystem::create_directories(folder);
    std::ofstream(demo.source_dir + "/demo.toml") << "caliper_demo = 1\n";
    const std::string original = "caliper_blueprint = 4\n[instrument]\ntitle = 'Meter'\n";
    std::ofstream(folder + "/meter.blueprint.toml") << original;
    std::ofstream(folder + "/meter.caliper.toml") <<
        "[instrument]\nid = 'sample.meter'\nname = 'Meter'\nversion = '1.0.0'\n"
        "kind = 'blueprint'\nblueprint = 'meter.blueprint.toml'\n";
    std::string workspace, error;
    REQUIRE_MESSAGE(caliper_host::materialize_demo_workspace(demo, root + "/demos", &workspace, &error), error);
    std::filesystem::copy(workspace, root + "/ws", std::filesystem::copy_options::recursive);

    const auto busy = root + "/lock-ready", held = root + "/lock-held", displayed = root + "/instrument-shown";
    const auto options = app_options(exe, root,
        "setup dismiss; page landing; key enter; page blueprint; tab meter; worker idle; press bar:build; "
        "press prop:blueprint.title; key cmd+a; type Edited Meter; key enter; tab marks meter Original · unsaved; "
        // A scan waits for the other process. The open document and its
        // controls must be visible before that process releases the lock.
        "touch " + busy + "; wait-file " + held + "; press page:home; page landing; "
        "key enter; page blueprint; item bar:build present; touch " + displayed + "; "
        "tab marks meter Original · unsaved; press bar:build; key cmd+z; "
        "tab marks meter Original; key cmd+shift+z; tab marks meter Original · unsaved; "
        "press page:new-instrument; save save; dialog Save as Copy; key enter; "
        "page blueprint; tab ready meter_copy; quit");
    caliper_test::BlueprintApp app(options);
    const bool lock_ready = app.until("[ui] touch lock-ready");
    bool shown = false;
    if (lock_ready) {
        // Release the lock before teardown joins the scan, even on a script error.
        std::error_code ec;
        caliper_workspace::WorkspaceLock lock(root + "/ws", ec);
        CHECK_FALSE(ec);
        std::ofstream{held};
        shown = app.until("[ui] touch instrument-shown");
    }
    const auto run = app.finish();
    INFO(run.err);
    REQUIRE(run.error.ok());
    if (!caliper_test::app_renderer_ready(run.err, run.status.code)) return;
    REQUIRE(run.status.success());
    REQUIRE(run.err.find("[ui] done") != std::string::npos);
    CHECK(lock_ready);
    CHECK(shown);
    const auto files = root + "/ws/instruments/";
    CHECK(read_text(files + "meter/meter.blueprint.toml") == original);
    CHECK(read_text(files + "meter_copy/meter_copy.blueprint.toml").find("Edited Meter") != std::string::npos);
}

// The driver acknowledges the press after the browser action closes the link file.
// Reopen it for each handoff. A buffered reader can retain EOF after an append.
static std::string browser_link(caliper_test::BlueprintApp& app, const std::string& file, int handoff) {
    if (!app.until("[ui] pressed page:browser")) return {};
    std::ifstream links(file);
    std::string url;
    for (int line = 1; line <= handoff; ++line)
        if (!std::getline(links, url)) return {};
    return url;
}

// Open in browser on a saved dashboard, in an app started without --api:
// the app starts Caliper API on loopback as the side chat does, and gives the
// link of the browser session to the test hook in place of the browser. The
// link carries a single-use launch code, never the person's session token,
// the API file's or the viewer's: it opens the blueprint page, which exchanges
// it once for the browser session, whose token reads the dashboard and
// nothing outside the person's own page.
// Without the hook, a hidden app refuses, says so, and starts nothing.
TEST_CASE("builder app: Open in browser gives a browser session's link, with the API it starts, to the test hook" *
          doctest::test_suite("app")) {
    const char* exe = caliper_test::app_executable();
    if (!exe) return;
    const char* offline = std::getenv(caliper_env::kAgentOffline);
    REQUIRE_MESSAGE((offline && std::string(offline) == "1"), "run this test through ctest, which sets the switch");
    const std::string root = app_root("builder-app-browser");
    const std::string link_file = root + "/link.txt", done = root + "/done";
    saved_dashboard(root);
    caliper_test::BlueprintApp app(app_options(exe, root,
        "page blueprint; tab ready run42-dashboard; press page:browser; wait-file " + done +
        "; browser note none; press bar:lock; browser note the browser also shows the unsaved changes; quit",
        {{caliper_env::kCommandScript, root + "/build.jsonl"}, {caliper_env::kTestOpenUrl, link_file}}));
    const auto url = browser_link(app, link_file, 1);
    // The link: the blueprint page on loopback, for this dashboard.
    const std::string base = "http://127.0.0.1:";
    int port = 0;
    std::string token, session;
    std::vector<std::string> file_tokens;   // the tokens of the API file
    if (!url.empty()) {
        REQUIRE(url.rfind(base, 0) == 0);
        port = std::atoi(url.c_str() + base.size());
        REQUIRE(url.find("/v0/blueprint?") != std::string::npos);
        CHECK(query_value(url, "instrument") == "run42-dashboard");
        token = query_value(url, "token");   // the launch code
        // caliper_net::random_token() makes each token: 32 characters of
        // base64url from 24 random bytes (src/protocol/net/hub.h).
        CHECK(token.size() == 32);
        // It opens the page, which exchanges it once for the browser session.
        const std::string target = url.substr(url.find("/v0/blueprint"));
        const Answer page = http(port, "GET", target);
        CHECK(page.status == 200);
        CHECK(page.body.find("<html") != std::string::npos);
        const Answer exchanged = http(port, "POST", "/v0/session", "Authorization: Bearer " + token + "\r\nContent-Length: 0\r\n");
        REQUIRE(exchanged.status == 200);
        session = json::parse(exchanged.body, nullptr, false).value("token", std::string());
        CHECK(session.size() == 32);
        // The session reads the dashboard's blueprint as the person's own page does.
        const std::string body = R"({"instrument":"run42-dashboard"})";
        const Answer blueprint = http(port, "POST", "/v0/commands/blueprint.get",
                                 "Authorization: Bearer " + session + "\r\nContent-Type: application/json\r\nContent-Length: " +
                                     std::to_string(body.size()) + "\r\n",
                                 body);
        CHECK(blueprint.status == 200);
        CHECK(blueprint.body.find("\"ok\":true") != std::string::npos);
        CHECK(blueprint.body.find("curves") != std::string::npos);
        // Nothing else: the API's other endpoints refuse the session and the used code.
        CHECK(http(port, "GET", "/v0/info", "Authorization: Bearer " + session + "\r\n").status == 403);
        CHECK(http(port, "GET", "/v0/instruments", "Authorization: Bearer " + session + "\r\n").status == 403);
        CHECK(http(port, "GET", "/v0/info?token=" + token).status == 401);
        // Neither is the API file's token, which outside agents use, nor the
        // viewer token of the file's read-only blueprint_url.
        const json api_file = json::parse(read_text(root + "/data/api.json"), nullptr, false);
        REQUIRE(api_file.is_object());
        CHECK(api_file.value("port", 0) == port);
        const std::string viewer_url = api_file.value("blueprint_url", std::string());
        file_tokens = {api_file.value("token", std::string()), query_value(viewer_url, "token")};
        CHECK(api_file.value("token", std::string()) != token);
        CHECK(api_file.value("token", std::string()) != session);
        CHECK(api_file.value("blueprint_url", std::string()).find(token) == std::string::npos);
        CHECK(api_file.value("blueprint_url", std::string()).find(session) == std::string::npos);
        // A second exchange of the code is refused, and it ends the session it opened.
        CHECK(http(port, "POST", "/v0/session", "Authorization: Bearer " + token + "\r\nContent-Length: 0\r\n").status == 401);
        CHECK(http(port, "POST", "/v0/commands/blueprint.get",
                   "Authorization: Bearer " + session + "\r\nContent-Type: application/json\r\nContent-Length: " +
                       std::to_string(body.size()) + "\r\n",
                   body).status == 401);
    }
    std::ofstream(done).close();
    const auto run = app.finish();
    INFO(run.err);
    REQUIRE(run.error.ok());
    if (!caliper_test::app_renderer_ready(run.err, run.status.code)) return;
    REQUIRE_FALSE(url.empty());
    CHECK(run.status.success());
    CHECK(run.err.find("[ui] done") != std::string::npos);
    // The API was started for the browser, on loopback. The app started it
    // itself, thus the complete output names the API file and holds no token.
    CHECK(run.err.find("[browser] Caliper API started on 127.0.0.1:" + std::to_string(port)) != std::string::npos);
    CHECK(run.out.find("[api] Caliper API on http://127.0.0.1:" + std::to_string(port)) != std::string::npos);
    CHECK(run.out.find("[api] Instruments in a browser: the link is blueprint_url in ") != std::string::npos);
    CHECK(run.out.find("session token") == std::string::npos);
    // Neither is a token on standard error, which has Activity's lines.
    REQUIRE(file_tokens.size() == 2);
    for (const std::string& secret : {token, session, file_tokens[0], file_tokens[1]}) {
        REQUIRE(secret.size() == 32);   // caliper_net::random_token(), as above
        CHECK(run.out.find(secret) == std::string::npos);
        CHECK(run.err.find(secret) == std::string::npos);
    }

    // Without the hook a hidden app opens nothing, says so, and starts no API.
    std::filesystem::remove(link_file);
    const auto refused = run_app(exe, root, "page blueprint; tab ready run42-dashboard; press page:browser; quit",
                                 {{caliper_env::kCommandScript, root + "/build.jsonl"}});
    INFO(refused.err);
    REQUIRE(refused.error.ok());
    CHECK(refused.status.success());
    if (!caliper_test::app_renderer_ready(refused.err, refused.status.code)) return;
    CHECK(refused.err.find("[ui] done") != std::string::npos);
    CHECK(refused.err.find("[browser] not opened: the app runs hidden") != std::string::npos);
    CHECK(refused.out.find("[api] Caliper API on") == std::string::npos);
    CHECK_FALSE(std::filesystem::exists(link_file));
}

// The app holds one browser session at most. A second Open in browser
// ends the session of the first link, the page's return to the app (the
// driver's `browser back`, which the app's plate will send) ends the second,
// and quit takes the API with it. Each ended token is refused at once.
TEST_CASE("builder app: the browser session ends at a new link, at the page's return to the app and at quit" *
          doctest::test_suite("app")) {
    const char* exe = caliper_test::app_executable();
    if (!exe) return;
    const char* offline = std::getenv(caliper_env::kAgentOffline);
    REQUIRE_MESSAGE((offline && std::string(offline) == "1"), "run this test through ctest, which sets the switch");
    const std::string root = app_root("builder-app-browser-session");
    const std::string link_file = root + "/link.txt";
    saved_dashboard(root);
    caliper_test::BlueprintApp app(app_options(exe, root,
        "page blueprint; tab ready run42-dashboard; press page:browser; wait-file " + root +
        "/first; press page:browser; wait-file " + root +
        "/second; browser back; wait-file " + root + "/back; quit",
        {{caliper_env::kCommandScript, root + "/build.jsonl"}, {caliper_env::kTestOpenUrl, link_file}}));
    int port = 0;
    auto open_session = [&](const std::string& url) {
        const std::string base = "http://127.0.0.1:";
        REQUIRE(url.rfind(base, 0) == 0);
        port = std::atoi(url.c_str() + base.size());
        const Answer a = http(port, "POST", "/v0/session",
                              "Authorization: Bearer " + query_value(url, "token") + "\r\nContent-Length: 0\r\n");
        return a.status == 200 ? json::parse(a.body, nullptr, false).value("token", std::string()) : std::string();
    };
    auto page = [&](const std::string& t) { return http(port, "GET", "/v0/blueprint", "Authorization: Bearer " + t + "\r\n").status; };
    std::string first, second;
    const std::string first_link = browser_link(app, link_file, 1);
    if (!first_link.empty()) {
        first = open_session(first_link);
        CHECK(first.size() == 32);
        CHECK(page(first) == 200);
    }
    std::ofstream(root + "/first").close();
    const std::string second_link = browser_link(app, link_file, 2);
    if (!second_link.empty()) {
        // The new link ended the first session; its code still opens the second.
        CHECK(page(first) == 401);
        second = open_session(second_link);
        CHECK(second.size() == 32);
        CHECK(page(second) == 200);
        CHECK(open_session(first_link).empty());
    }
    std::ofstream(root + "/second").close();
    if (!second.empty()) {
        REQUIRE(app.until("[ui] the page came back from the browser"));
        CHECK(page(second) == 401);
        CHECK(http(port, "DELETE", "/v0/session", "Authorization: Bearer " + second + "\r\n").status == 401);
    }
    std::ofstream(root + "/back").close();
    const auto run = app.finish();
    INFO(run.err);
    REQUIRE(run.error.ok());
    if (!caliper_test::app_renderer_ready(run.err, run.status.code)) return;
    REQUIRE_FALSE(second.empty());
    CHECK(run.status.success());
    CHECK(run.err.find("[ui] done") != std::string::npos);
    CHECK(run.err.find("[browser] the browser session ended: the page came back to the app") != std::string::npos);
    // After quit nothing answers on the port, the session's token included.
    CHECK(page(second) == 0);
    CHECK(run.err.find(first) == std::string::npos);
    CHECK(run.err.find(second) == std::string::npos);
}

// Open in browser when the app cannot hand over a link (here the test hook's
// file cannot be written) gives no link out, so it stops the API that it
// alone started, and its API file goes with it, while the app runs on.
TEST_CASE("builder app: Open in browser stops the API it started when no link is handed over" *
          doctest::test_suite("app")) {
    const char* exe = caliper_test::app_executable();
    if (!exe) return;
    const std::string root = app_root("builder-app-browser-refused");
    saved_dashboard(root);
    const auto run = run_app(exe, root,
                             "page blueprint; tab ready run42-dashboard; press page:browser; files " + root +
                                 "/data api.json 0; quit",
                             {{caliper_env::kCommandScript, root + "/build.jsonl"},
                              {caliper_env::kTestOpenUrl, root + "/no-such-folder/link.txt"}});
    INFO(run.err);
    REQUIRE(run.error.ok());
    if (!caliper_test::app_renderer_ready(run.err, run.status.code)) return;
    CHECK(run.status.success());
    CHECK(run.err.find("[browser] Caliper API started on 127.0.0.1:") != std::string::npos);
    CHECK(run.err.find("[browser] Caliper API stopped on 127.0.0.1:") != std::string::npos);
    CHECK(run.err.find("[ui] done") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(root + "/data/api.json"));
}

TEST_CASE("builder app: Open in browser of an app without WebAssembly views gives the reason and starts no API" *
          doctest::test_suite("app")) {
    const char* exe = caliper_test::app_executable();
    if (!exe) return;
    const std::string root = app_root("builder-app-browser-no-views");
    saved_dashboard(root);
    const auto options = app_options(exe, root, "page blueprint; tab ready run42-dashboard; press page:browser; quit",
                                     {{caliper_env::kCommandScript, root + "/build.jsonl"},
                                      {caliper_env::kTestOpenUrl, root + "/link.txt"}});
    std::filesystem::remove_all(root + "/views");
    const auto run = caliper_test::BlueprintApp(options).finish();
    INFO(run.err);
    REQUIRE(run.error.ok());
    if (!caliper_test::app_renderer_ready(run.err, run.status.code)) return;
    CHECK(run.status.success());
    CHECK(run.err.find("[browser] not opened: " + kNoViews) != std::string::npos);
    CHECK(run.err.find("[browser] Caliper API started") == std::string::npos);
    CHECK_FALSE(std::filesystem::exists(root + "/link.txt"));
}

// The app at rest has no open work, thus a press step on a control that the page does not have ends the script.
TEST_CASE("builder app: a press step on a missing control stops the script and names the controls of the page" *
          doctest::test_suite("app")) {
    const char* exe = caliper_test::app_executable();
    if (!exe) return;
    const std::string root = app_root("builder-app-press-missing");
    std::string steps, stop = "[ui] stopped: press no-such-control: the ";
    std::vector<caliper_builder::acp::EnvVar> env;
    SUBCASE("the start screen") {
        steps = "page landing; press section:demos; ";
        stop += "landing";
    }
    SUBCASE("the page of a dashboard") {
        saved_dashboard(root);
        steps = "page blueprint; tab ready run42-dashboard; ";
        env = {{caliper_env::kCommandScript, root + "/build.jsonl"}};
        stop += "blueprint";
    }
    const auto run = run_app(exe, root, steps + "press no-such-control; quit", env);
    INFO(run.err);
    REQUIRE(run.error.ok());
    if (!caliper_test::app_renderer_ready(run.err, run.status.code)) return;
    CHECK(run.err.find(stop + " page has no such control, and the app has no open work. It has ") != std::string::npos);
    CHECK(run.err.find("[ui] done") == std::string::npos);
}

// An agent that opens the dashboard the blueprint page already shows keeps its row
// ACTIVE: the page matches the shown instrument's entry whether it is READY or
// already ACTIVE.
TEST_CASE("builder app: an agent's instrument.open of the dashboard on screen keeps its row ACTIVE" *
          doctest::test_suite("app")) {
    const char* exe = caliper_test::app_executable();
    if (!exe) return;
    const std::string root = app_root("builder-app-active");
    saved_dashboard(root);
    const std::string done = root + "/done";
    caliper_test::BlueprintApp app(app_options(exe, root,
        "page blueprint; tab ready run42-dashboard; tab run42-dashboard; wait-file " + done + "; quit",
        {{caliper_env::kCommandScript, root + "/build.jsonl"}}, caliper_test::with_api(root, {})));
    std::string before, after;
    bool opened = false;
    if (app.until("[ui] selected project tab run42-dashboard")) {
        const json api = json::parse(read_text(root + "/data/api.json"), nullptr, false);
        const int port = api.is_object() ? api.value("port", 0) : 0;
        const std::string auth = "Authorization: Bearer " + (api.is_object() ? api.value("token", std::string()) : "") + "\r\n";
        const auto status_of = [&] {
            const Answer a = http(port, "GET", "/v0/instruments", auth);
            const json j = json::parse(a.body, nullptr, false);
            if (j.is_object() && j.contains("instruments"))
                for (const auto& e : j["instruments"])
                    if (e.value("id", std::string()) == "local.run42-dashboard") return e.value("status", std::string());
            return std::string("missing");
        };
        before = status_of();
        const std::string body = R"({"id":"run42-dashboard"})";
        const Answer open = http(port, "POST", "/v0/commands/instrument.open",
                                 auth + "Content-Type: application/json\r\nContent-Length: " +
                                     std::to_string(body.size()) + "\r\n",
                                 body);
        opened = open.status == 200 && open.body.find("\"ok\":true") != std::string::npos;
        after = status_of();   // a later frame than the one that ran the open
    }
    std::ofstream(done).close();
    const auto run = app.finish();
    INFO(run.err);
    REQUIRE(run.error.ok());
    if (!caliper_test::app_renderer_ready(run.err, run.status.code)) return;
    CHECK(before == "ACTIVE");
    CHECK(opened);
    CHECK(after == "ACTIVE");
    CHECK(run.status.success());
    CHECK(run.err.find("[ui] done") != std::string::npos);
}
