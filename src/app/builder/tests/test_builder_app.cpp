// Browser access, workspace changes and API commands during draw.
// The app suite runs Caliper with a hidden window. The opener tests run in process.
#include "protocol/env_gen.h"
#include "blueprint_test_workspace.h"
#include "../../../../tests/support/gpu_skip.h"
#include "../../../../tests/support/test_proc.h"

#include "runtime/embed/core_lifecycle.h"
#include "app/builder/demo_files.h"
#include "core/workspace/workspace_files.h"
#include "app/api/app_api.h"
#include "app/platform/open_url.h"

#include <core/platform/subprocess.h>
#include <core/commands/journal.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#ifndef _WIN32
#include <arpa/inet.h>
#ifdef __APPLE__
#include <libproc.h>
#include <sys/sysctl.h>
#endif
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace blueprint_test;
using nlohmann::json;

#ifndef _WIN32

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

// The value of `key` in a URL's query, "" when it has none.
std::string query_value(const std::string& url, const std::string& key) {
    const size_t q = url.find('?');
    if (q == std::string::npos) return {};
    std::string rest = url.substr(q + 1);
    while (!rest.empty()) {
        const size_t amp = rest.find('&');
        const std::string part = rest.substr(0, amp);
        if (part.rfind(key + "=", 0) == 0) return part.substr(key.size() + 1);
        if (amp == std::string::npos) break;
        rest = rest.substr(amp + 1);
    }
    return {};
}

// The token after `mark` in `text`, as the API's start line prints it.
std::string token_after(const std::string& text, const std::string& mark) {
    const size_t at = text.find(mark);
    if (at == std::string::npos) return {};
    size_t e = at + mark.size();
    while (e < text.size() && (std::isalnum((unsigned char)text[e]) || text[e] == '_' || text[e] == '-')) ++e;
    return text.substr(at + mark.size(), e - at - mark.size());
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
                                        std::vector<caliper_builder::acp::EnvVar> env = {},
                                        std::vector<std::string> args = {}) {
    caliper_builder::acp::SpawnOptions o;
    o.argv = {exe, "--hidden", "--workspace", root + "/ws"};
    for (auto& a : args) o.argv.push_back(a);
    o.env = {{caliper_env::kDataDir, root + "/data"},
             {caliper_env::kUserInstrumentsDir, root + "/apps"},
             {caliper_env::kWindowSize, "1440x900"},
             {caliper_env::kAgentOffline, "1"},
             {caliper_env::kTestBlueprintUi, script},
             {caliper_env::kTestBlueprintUiShots, root + "/shots"}};
    // A variable of `env` replaces the default of the same name.
    for (auto& e : env) {
        auto same = std::find_if(o.env.begin(), o.env.end(), [&](const auto& d) { return d.name == e.name; });
        if (same != o.env.end()) *same = e;
        else o.env.push_back(e);
    }
    o.env_remove = {caliper_env::kApi};
    return o;
}

caliper_builder::acp::RunResult run_app(const std::string& exe, const std::string& root, const std::string& script,
                                       std::vector<caliper_builder::acp::EnvVar> env = {},
                                       std::vector<std::string> args = {}) {
    env.insert(env.begin(), caliper_builder::acp::EnvVar{caliper_env::kExitAfter, "150"});
    const auto o = app_options(exe, root, script, std::move(env), std::move(args));
    caliper_builder::acp::RunLimits lim;
    lim.timeout_ms = 200000;
    lim.max_output_bytes = 16u << 20;
    return caliper_builder::acp::run_process(o, lim);
}

// Direct runs can omit the app. A required GPU run must exercise it.
// The device control in Testing, GPU Tests, applies before any child starts.
const char* app_executable() {
    const char* exe = std::getenv(caliper_env::kTestCaliperExe);
    if (!exe || !*exe) {
        REQUIRE_MESSAGE(!caliper_test::require_gpu(), "missing " << std::string(caliper_env::kTestCaliperExe));
        MESSAGE("caliper_builder_app skipped: needs " << std::string(caliper_env::kTestCaliperExe));
        return nullptr;
    }
    if (caliper_test::force_no_gpu()) {
        CALIPER_NOTE_NO_GPU("no device by request of " << std::string(caliper_env::kTestForceNoGpu));
        return nullptr;
    }
    return exe;
}

// The app and test link the same core. Ask it which backend the child must
// report. Selection alone cannot show that the child started the renderer.
bool app_renderer_ready(const std::string& log, int code) {
    std::string why;
    const auto renderer = caliper_host::core_select_renderer(&why);
    REQUIRE_MESSAGE(renderer, why);
    const std::string backend = renderer->name();
    const auto start = caliper_test::app_renderer_start(log, code, backend);
    if (start == caliper_test::AppRendererStart::no_device) {
        CALIPER_NOTE_NO_GPU("no device for " << backend);
        return false;
    }
    REQUIRE_MESSAGE(start == caliper_test::AppRendererStart::started, "expected [renderer] " << backend);
    return true;
}

std::string app_root(const std::string& name) {
    const std::string root = fresh_dir(name);
    for (const auto& d : {root + "/shots", root + "/data", root + "/apps", root + "/ws"})
        std::filesystem::create_directories(d);
    return root;
}

}  // namespace

// Caliper API as the app runs it, on a free port, with its API file in a folder of the test.
static void start_api(caliper_host::AppApi& api, const std::string& name) {
    caliper_host::CommandLine cl;
    cl.api_port = 0;
    std::ostringstream out;
    std::string err;
    REQUIRE_MESSAGE(api.start(cl, "this test draws no frame", fresh_dir(name), out, &err), err);
}

static std::vector<std::string> g_opened;   // the links that the test's opener was handed
static bool record_link(const caliper_host::BrowserLink& link, std::string*) {
    g_opened.push_back(link.url());
    return true;
}

#ifdef __APPLE__
// The command lines of every process whose arguments this user can read
// (KERN_PROCARGS2), read without starting a process.
static std::string all_command_lines() {
    std::vector<pid_t> pids(4096);
    const int bytes = proc_listallpids(pids.data(), (int)(pids.size() * sizeof(pid_t)));
    const int n = bytes > 0 ? std::min<int>(bytes, (int)pids.size()) : 0;
    int argmax = 0;
    size_t len = sizeof argmax;
    int max_mib[2] = {CTL_KERN, KERN_ARGMAX};
    if (sysctl(max_mib, 2, &argmax, &len, nullptr, 0) != 0 || argmax <= 0) argmax = 1 << 20;
    std::string all, buf((size_t)argmax, '\0');
    for (int i = 0; i < n; ++i) {
        int mib[3] = {CTL_KERN, KERN_PROCARGS2, pids[i]};
        size_t size = buf.size();
        if (pids[i] > 0 && sysctl(mib, 3, buf.data(), &size, nullptr, 0) == 0) all.append(buf.data(), size).push_back('\n');
    }
    return all;
}

// The link of Open in browser carries a launch code, which a command line
// would show to every local user (ps): it goes to the browser in this process,
// and no process holds it on its command line. The system's opener would open
// the person's browser, thus the test hands the link to its own.
TEST_CASE("builder app: Open in browser's link reaches the browser with no process holding it on a command line") {
    caliper_host::AppApi api;
    start_api(api, "builder-app-link-process");
    std::string why;
    const auto link = api.browser_link("training-run", &why);
    REQUIRE_MESSAGE(link.has_value(), why);
    const std::string code = query_value(link->url(), "token");
    REQUIRE_FALSE(code.empty());
    REQUIRE(all_command_lines().find(code) == std::string::npos);
    g_opened.clear();
    caliper_host::set_url_opener(record_link);
    std::vector<pid_t> children(256);
    const int before = proc_listchildpids(getpid(), children.data(), (int)(children.size() * sizeof(pid_t)));
    const bool opened = caliper_host::open_in_default_browser(*link, &why);
    const int after = proc_listchildpids(getpid(), children.data(), (int)(children.size() * sizeof(pid_t)));
    const std::string lines = all_command_lines();
    caliper_host::set_url_opener(nullptr);
    CHECK(opened);
    CHECK(g_opened == std::vector<std::string>{link->url()});
    CHECK(after == before);
    CHECK(lines.find(code) == std::string::npos);
}
#endif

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

// The browser's opener is started with the standard descriptors only: a
// descriptor of the app that is not marked close-on-exec, such as a listening
// socket's, never reaches it or the browser it starts.
TEST_CASE("builder app: the browser's opener gets only the standard descriptors") {
    const std::string root = fresh_dir("builder-app-opener");
    const std::string out = root + "/fds.txt";
    int p[2];
    REQUIRE(::pipe(p) == 0);
    // Two descriptors without close-on-exec, as a careless one is, at numbers
    // the child's own (the listing's directory) never take.
    REQUIRE(::dup2(p[0], 57) == 57);
    REQUIRE(::dup2(p[1], 58) == 58);
    std::string why;
    REQUIRE_MESSAGE(caliper_host::spawn_detached({"/bin/sh", "-c", "ls /dev/fd > '" + out + "'"}, &why), why);
    std::string listed;
    for (int i = 0; i < 200 && listed.find('\n') == std::string::npos; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        listed = std::filesystem::exists(out) ? read_text(out) : std::string();
    }
    ::close(57);
    ::close(58);
    ::close(p[0]);
    ::close(p[1]);
    INFO("the child's descriptors: " << listed);
    std::vector<std::string> fds;
    {
        std::istringstream in(listed);
        for (std::string f; in >> f;) fds.push_back(f);
    }
    REQUIRE_FALSE(fds.empty());
    CHECK(std::find(fds.begin(), fds.end(), "57") == fds.end());
    CHECK(std::find(fds.begin(), fds.end(), "58") == fds.end());
    for (const char* std_fd : {"0", "1", "2"}) CHECK(std::find(fds.begin(), fds.end(), std_fd) != fds.end());
}

// New Project asks "Save changes?" before it makes its folder, so Cancel
// leaves nothing on disk.
TEST_CASE("builder app: Open Project and New Project open their folder as the workspace and put it first in the recent "
          "projects"
#ifdef __APPLE__
          " (F2 for Open Project)"
#endif
          * doctest::test_suite("app")) {
    const char* exe = app_executable();
    if (!exe) return;
    const std::string root = app_root("recent-projects");
    // Another project with one instrument, for Open Project.
    const std::string board = root + "/beta/instruments/board";
    std::filesystem::create_directories(board);
    std::ofstream(board + "/board.caliper.toml") << "[instrument]\nid = 'local.board'\nname = 'Board'\nversion = '1.0.0'\n"
                                                    "kind = 'blueprint'\nblueprint = 'board.blueprint.toml'\n";
    std::ofstream(board + "/board.blueprint.toml") << "caliper_blueprint = 4\n[instrument]\ntitle = 'Board'\n";
    const auto run = run_app(exe, root,
        "page landing; landing recent ws:OPEN; "
#ifdef __APPLE__
        "key f2; "
#else
        "click button:open-project; "
#endif
        "landing choose " + root + "/beta; page blueprint; tabs board; tab board; click page:home; page landing; "
        "landing recent beta:OPEN,ws; "
        "click button:new-project; click new-project:name; type gamma; click new-project:location; type " + root +
        "; click new-project:create; page blueprint; tabs none; click page:home; page landing; "
        "landing recent gamma:OPEN,beta,ws; "
        // New Project over unsaved changes asks first, and Cancel makes no folder.
        "key enter; page blueprint; click empty:new-instrument; hold empty:new-instrument until canvas; click page:home; page landing; "
        "click button:new-project; click new-project:name; type delta; click new-project:location; type " + root +
        "; click new-project:create; save until; save cancel; page landing; landing recent gamma:OPEN,beta,ws; quit");
    INFO("stderr tail: " << run.err.substr(run.err.size() > 4000 ? run.err.size() - 4000 : 0));
    REQUIRE(run.error.ok());
    if (!app_renderer_ready(run.err, run.status.code)) return;
    CHECK(run.status.success());
    CHECK(run.err.find("[ui] Projects lists recent beta:OPEN,ws") != std::string::npos);
    CHECK(run.err.find("[ui] selected project tab board") != std::string::npos);
    CHECK(run.err.find("[ui] the project tabs are none") != std::string::npos);
    CHECK(run.err.find("[ui] Projects lists recent gamma:OPEN,beta,ws") != std::string::npos);
    CHECK(run.err.find("[ui] done") != std::string::npos);
    CHECK(std::filesystem::is_directory(root + "/gamma"));
    CHECK(run.err.find("[save] Cancel: open delta is not done") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(root + "/delta"));
    // The list's file in the app-data folder, newest first.
    std::ifstream in(root + "/data/recent-projects.json");
    std::stringstream text;
    text << in.rdbuf();
    const std::string list = text.str();
    const size_t gamma = list.find("/gamma\""), beta = list.find("/beta\""), ws = list.find("/ws\"");
    REQUIRE(gamma != std::string::npos);
    REQUIRE(beta != std::string::npos);
    REQUIRE(ws != std::string::npos);
    CHECK(gamma < beta);
    CHECK(beta < ws);
}

// A project tab's menu holds the file actions that the start screen's
// Inspector held (Open as Copy, Duplicate, Rename, Remove), with the same
// dialogs and checks; a tab shows Original and unsaved as its marks.
TEST_CASE("builder app: a project tab's file actions preserve the original and save edited copies" * doctest::test_suite("app")) {
    const char* exe = app_executable();
    if (!exe) return;
    const std::string root = app_root("saved-row-actions");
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

    const auto extra = root + "/ws/instruments/meter/alternate.caliper.toml";
    std::ofstream(extra) << "[instrument]\nid = 'sample.alternate'\nname = 'Alternate'\nversion = '1.0.0'\n"
                            "kind = 'blueprint'\nblueprint = 'meter.blueprint.toml'\n";
    const auto busy = root + "/lock-ready", held = root + "/lock-held", displayed = root + "/instrument-shown";
    const auto proposed = root + "/copy-proposed", taken = root + "/copy-taken";
    const auto options = app_options(exe, root,
        // The project opens in its workspace on its first tab, the bundled original. The
        // alternate manifest is not a saved instrument: it has no tab and so no file actions.
        "setup dismiss; page landing; key enter; page blueprint; tab meter; tabs meter; tab marks meter Original; "
        "menu tab:meter; click tab-menu:open-copy; "
        "dialog Open as Copy; type Racing Copy; touch " + proposed + "; wait-file " + taken + "; "
        "key enter; dialog Open as Copy; key escape; menu tab:meter; click tab-menu:open-copy; "
        "dialog Open as Copy; type Meter; key enter; dialog Open as Copy; key escape; "
        "menu tab:meter; click tab-menu:open-copy; dialog Open as Copy; key enter; page blueprint; "
        "tab meter_copy; click tab:meter; tab meter; click tab:meter_copy; tab meter_copy; "
        "click bar:build; click prop:blueprint.description; type Tab edit; key enter; "
        "click tab:meter; save cancel; tab meter_copy; click tab:meter; save save; tab meter; click tab:meter_copy; tab meter_copy; "
        // Don't Save switches tabs. The focused race case in the page fixture
        // controls when the pending navigation completes.
        "click bar:build; click prop:blueprint.description; type Discard this; key enter; "
        "click tab:meter; save dont-save; tab meter; click tab:meter_copy; tab meter_copy; "
        "click page:home; page landing; key enter; page blueprint; tab meter_copy; "
        "tab marks meter_copy none; tab ready meter_copy; menu tab:meter_copy; "
        "click tab-menu:duplicate; dialog Duplicate; key enter; tab marks meter_copy_copy none; tab ready meter_copy_copy; "
        "menu tab:meter_copy_copy; click tab-menu:rename; dialog Rename; type spare; key enter; tab marks spare none; tab ready spare; "
        "menu tab:meter_copy; click tab-menu:duplicate; dialog Duplicate; key enter; tab marks meter_copy_copy_2 none; tab ready meter_copy_copy_2; "
        "menu tab:spare; click tab-menu:remove; dialog Remove; key enter; "
        "tabs meter,meter_copy,meter_copy_copy_2; worker idle; click tab:meter; tab meter; click bar:build; "
        "click prop:blueprint.title; key cmd+a; type Edited Meter; key enter; tab marks meter Original · unsaved; "
        // A scan waits for the other process. The open document and its
        // controls must be visible before that process releases the lock.
        "touch " + busy + "; wait-file " + held + "; click page:home; page landing; "
        "key enter; page blueprint; item bar:build present; touch " + displayed + "; "
        "tab marks meter Original · unsaved; click bar:build; key cmd+z; "
        "click page:home; page landing; key enter; page blueprint; tab marks meter Original; click bar:build; key cmd+shift+z; "
        "click page:home; page landing; key enter; page blueprint; tab marks meter Original · unsaved; "
        "click bar:build; key cmd+s; dialog Save as Copy; type edited; key enter; page blueprint; tab marks edited none; tab ready edited; "
        "tab marks meter Original; click tab:meter; tab meter; click bar:build; click prop:blueprint.title; key cmd+a; "
        "type Before Leave; key enter; tab marks meter Original · unsaved; click page:new-instrument; "
        "save save; dialog Save as Copy; type retained; key enter; page blueprint; tab marks retained none; tab ready retained; quit");
    using namespace caliper_builder::acp;
    caliper_builder::Error spawn_error;
    auto app = Process::spawn(options, &spawn_error);
    REQUIRE_MESSAGE(app, spawn_error.message);
    app->close_stdin();
    // Read stderr events from the driver. EOF also ends the sequence when
    // the app exits before a checkpoint.
    std::thread stdout_reader([&] {
        char bytes[4096];
        size_t size = 0;
        for (;;) {
            const auto result = app->read_stdout(bytes, sizeof bytes, &size, -1);
            if (result == IoStatus::eof || result == IoStatus::error) return;
        }
    });
    std::optional<caliper_workspace::WorkspaceLock> lock;
    std::string log, partial;
    const std::string copy_event = "[ui] touch copy-proposed";
    const std::string lock_event = "[ui] touch lock-ready";
    const std::string display_event = "[ui] touch instrument-shown";
    std::vector<std::string> events;
    char bytes[4096];
    size_t size = 0;
    IoStatus read_status;
    for (;;) {
        read_status = app->read_stderr(bytes, sizeof bytes, &size, -1);
        if (read_status == IoStatus::eof || read_status == IoStatus::error) break;
        if (read_status != IoStatus::ok) continue;
        log.append(bytes, size);
        partial.append(bytes, size);
        size_t newline;
        while ((newline = partial.find('\n')) != std::string::npos) {
            const std::string line = partial.substr(0, newline);
            partial.erase(0, newline + 1);
            if (line == copy_event) {
                events.push_back(line);
                std::error_code ec;
                CHECK(std::filesystem::create_directory(root + "/ws/instruments/racing_copy", ec));
                std::ofstream{taken};
            } else if (line == lock_event) {
                events.push_back(line);
                std::error_code ec;
                lock.emplace(root + "/ws", ec);
                CHECK_FALSE(ec);
                std::ofstream{held};
            } else if (line == display_event) {
                events.push_back(line);
                lock.reset();
            } else if (line.rfind("[ui] stopped:", 0) == 0) {
                // Teardown joins the scan. It needs the lock even on a failed assertion.
                lock.reset();
                ::kill(app->pid(), SIGTERM);
            }
        }
    }
    lock.reset();
    if (read_status == IoStatus::error) ::kill(app->pid(), SIGTERM);
    stdout_reader.join();
    ExitStatus status;
    REQUIRE(app->wait_for(-1, &status));
    INFO(log);
    if (!app_renderer_ready(log, status.code)) return;
    REQUIRE(status.success());
    REQUIRE(log.find("[ui] done") != std::string::npos);
    CHECK(events == std::vector<std::string>{copy_event, lock_event, display_event});
    const auto files = root + "/ws/instruments/";
    CHECK(read_text(files + "meter/meter.blueprint.toml") == original);
    CHECK(std::filesystem::is_empty(files + "racing_copy"));
    const auto journal = caliper_builder::read_journal(root + "/ws/journal/commands.jsonl");
    std::vector<std::string> refused;
    for (const auto& event : journal.events)
        if (event.name == "instrument.copy" && !event.ok) refused.push_back(event.args.at("id").get<std::string>());
    CHECK(refused == std::vector<std::string>{"racing_copy"});
    CHECK(read_text(files + "meter_copy/meter_copy.blueprint.toml").find("Meter Copy") != std::string::npos);
    CHECK(read_text(files + "meter_copy/meter_copy.blueprint.toml").find("Tab edit") != std::string::npos);
    CHECK(read_text(files + "meter_copy/meter_copy.caliper.toml").find("Meter Copy") != std::string::npos);
    CHECK(read_text(files + "meter_copy_copy_2/meter_copy_copy_2.blueprint.toml").find("Meter Copy Copy 2") != std::string::npos);
    CHECK(read_text(files + "edited/edited.blueprint.toml").find("Edited Meter") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(files + "meter_copy_copy"));
    CHECK_FALSE(std::filesystem::exists(files + "spare"));
    CHECK(read_text(files + "retained/retained.blueprint.toml").find("Before Leave") != std::string::npos);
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
    const char* exe = app_executable();
    if (!exe) return;
    const char* offline = std::getenv(caliper_env::kAgentOffline);
    REQUIRE_MESSAGE((offline && std::string(offline) == "1"), "run this test through ctest, which sets the switch");
    const std::string root = fresh_dir("builder-app-browser");
    const std::string shots = root + "/shots", link_file = root + "/link.txt", done = root + "/done";
    for (const auto& d : {shots, root + "/data", root + "/apps"}) std::filesystem::create_directories(d);
    saved_dashboard(root);
    auto spawn = [&](bool hook, const std::string& script) {
        caliper_builder::acp::SpawnOptions o;
        o.argv = {exe, "--hidden", "--workspace", root + "/ws"};
        o.env = {{caliper_env::kDataDir, root + "/data"},
                 {caliper_env::kUserInstrumentsDir, root + "/apps"},
                 {caliper_env::kWindowSize, "1440x900"},
                 {caliper_env::kAgentOffline, "1"},
                 {caliper_env::kCommandScript, root + "/build.jsonl"},
                 {caliper_env::kTestBlueprintUi, script},
                 {caliper_env::kTestBlueprintUiShots, shots},
                 {caliper_env::kExitAfter, "150"}};
        if (hook) o.env.push_back({caliper_env::kTestOpenUrl, link_file});
        o.env_remove = {caliper_env::kApi};
        caliper_builder::acp::RunLimits lim;
        lim.timeout_ms = 200000;
        lim.max_output_bytes = 16u << 20;
        return caliper_builder::acp::run_process(o, lim);
    };

    // With the hook: the app runs on while the test opens the link.
    caliper_builder::acp::RunResult run;
    std::atomic<bool> ended{false};
    std::thread app([&] {
        run = spawn(true, "wait 60; page blueprint; wait 20; click page:browser; wait 20; leave; wait 5; shot browser; "
                          "wait-file " + done + "; quit");
        ended = true;
    });
    std::string url;
    for (int i = 0; i < 1800 && url.empty() && !ended; ++i) {
        std::ifstream in(link_file);
        std::string line;
        if (std::getline(in, line) && line.find("instrument=") != std::string::npos) url = line;
        else std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    // The link: the blueprint page on loopback, for this dashboard.
    const std::string base = "http://127.0.0.1:";
    int port = 0;
    std::string token, session;
    if (!url.empty()) {
        CHECK(url.rfind(base, 0) == 0);
        port = std::atoi(url.c_str() + base.size());
        CHECK(url.find("/v0/blueprint?") != std::string::npos);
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
    app.join();
    INFO("stderr tail: " << run.err.substr(run.err.size() > 4000 ? run.err.size() - 4000 : 0));
    REQUIRE(run.error.ok());
    if (!app_renderer_ready(run.err, run.status.code)) return;
    REQUIRE_FALSE(url.empty());
    CHECK(run.status.success());
    CHECK(run.err.find("[ui] done") != std::string::npos);
    // The API was started for the browser, on loopback, with the line --api
    // prints; the person's session token is on that line and not in the link.
    CHECK(run.err.find("[browser] Caliper API started on 127.0.0.1:" + std::to_string(port)) != std::string::npos);
    const std::string person = token_after(run.out, "with the session token ");
    CHECK(person.size() == 32);   // caliper_net::random_token(), as above
    CHECK(person != token);
    CHECK(url.find(person) == std::string::npos);
    // The tokens are never written to standard error or into Activity's lines.
    CHECK(run.err.find(token) == std::string::npos);
    if (!session.empty()) CHECK(run.err.find(session) == std::string::npos);
    CHECK(std::filesystem::is_regular_file(shots + "/browser.png"));

    // Without the hook a hidden app opens nothing, says so, and starts no API.
    std::filesystem::remove(link_file);
    const auto refused = spawn(false, "wait 60; page blueprint; wait 20; click page:browser; wait 20; quit");
    INFO("stderr tail: " << refused.err.substr(refused.err.size() > 4000 ? refused.err.size() - 4000 : 0));
    REQUIRE(refused.error.ok());
    CHECK(refused.status.success());
    if (!app_renderer_ready(refused.err, refused.status.code)) return;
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
    const char* exe = app_executable();
    if (!exe) return;
    const char* offline = std::getenv(caliper_env::kAgentOffline);
    REQUIRE_MESSAGE((offline && std::string(offline) == "1"), "run this test through ctest, which sets the switch");
    const std::string root = fresh_dir("builder-app-browser-session");
    const std::string link_file = root + "/link.txt";
    for (const auto& d : {root + "/data", root + "/apps"}) std::filesystem::create_directories(d);
    saved_dashboard(root);
    caliper_builder::acp::SpawnOptions o;
    o.argv = {exe, "--hidden", "--workspace", root + "/ws"};
    o.env = {{caliper_env::kDataDir, root + "/data"},
             {caliper_env::kUserInstrumentsDir, root + "/apps"},
             {caliper_env::kWindowSize, "1440x900"},
             {caliper_env::kAgentOffline, "1"},
             {caliper_env::kCommandScript, root + "/build.jsonl"},
             {caliper_env::kTestOpenUrl, link_file},
             {caliper_env::kTestBlueprintUi,
              "wait 60; page blueprint; wait 20; click page:browser; wait-file " + root + "/first; click page:browser; "
              "wait-file " + root + "/second; browser back; wait-file " + root + "/back; quit"},
             {caliper_env::kExitAfter, "150"}};
    o.env_remove = {caliper_env::kApi};
    caliper_builder::acp::RunLimits lim;
    lim.timeout_ms = 200000;
    lim.max_output_bytes = 16u << 20;
    caliper_builder::acp::RunResult run;
    std::atomic<bool> ended{false};
    std::thread app([&] {
        run = caliper_builder::acp::run_process(o, lim);
        ended = true;
    });
    // The nth link the app handed to the hook, once it is there; "" when the app ended first.
    auto link = [&](size_t n) {
        while (!ended) {
            std::ifstream in(link_file);
            std::vector<std::string> lines;
            for (std::string line; std::getline(in, line);)
                if (line.find("instrument=") != std::string::npos) lines.push_back(line);
            if (lines.size() >= n) return lines[n - 1];
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        return std::string();
    };
    int port = 0;
    auto open_session = [&](const std::string& url) {
        port = std::atoi(url.c_str() + std::string("http://127.0.0.1:").size());
        const Answer a = http(port, "POST", "/v0/session",
                              "Authorization: Bearer " + query_value(url, "token") + "\r\nContent-Length: 0\r\n");
        return a.status == 200 ? json::parse(a.body, nullptr, false).value("token", std::string()) : std::string();
    };
    auto page = [&](const std::string& t) { return http(port, "GET", "/v0/blueprint", "Authorization: Bearer " + t + "\r\n").status; };
    std::string first, second;
    const std::string first_link = link(1);
    if (!first_link.empty()) {
        first = open_session(first_link);
        CHECK(first.size() == 32);
        CHECK(page(first) == 200);
    }
    std::ofstream(root + "/first").close();
    const std::string second_link = link(2);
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
        // Hang guard: bounds the wait for the driver's step, not a speed bar.
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (page(second) == 200 && std::chrono::steady_clock::now() < end && !ended)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        CHECK(page(second) == 401);
        CHECK(http(port, "DELETE", "/v0/session", "Authorization: Bearer " + second + "\r\n").status == 401);
    }
    std::ofstream(root + "/back").close();
    app.join();
    INFO("stderr tail: " << run.err.substr(run.err.size() > 4000 ? run.err.size() - 4000 : 0));
    REQUIRE(run.error.ok());
    if (!app_renderer_ready(run.err, run.status.code)) return;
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
    const char* exe = app_executable();
    if (!exe) return;
    const std::string root = app_root("builder-app-browser-refused");
    saved_dashboard(root);
    const auto run = run_app(exe, root,
                             "wait 60; page blueprint; wait 20; click page:browser; wait 20; files " + root +
                                 "/data api.json 0; quit",
                             {{caliper_env::kCommandScript, root + "/build.jsonl"},
                              {caliper_env::kTestOpenUrl, root + "/no-such-folder/link.txt"}});
    INFO("stderr tail: " << run.err.substr(run.err.size() > 4000 ? run.err.size() - 4000 : 0));
    REQUIRE(run.error.ok());
    if (!app_renderer_ready(run.err, run.status.code)) return;
    CHECK(run.status.success());
    CHECK(run.err.find("[browser] Caliper API started on 127.0.0.1:") != std::string::npos);
    CHECK(run.err.find("[browser] Caliper API stopped on 127.0.0.1:") != std::string::npos);
    CHECK(run.err.find("[ui] done") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(root + "/data/api.json"));
}

// An agent that opens the dashboard the blueprint page already shows keeps its row
// ACTIVE: the page matches the shown instrument's entry whether it is READY or
// already ACTIVE.
TEST_CASE("builder app: an agent's instrument.open of the dashboard on screen keeps its row ACTIVE" *
          doctest::test_suite("app")) {
    const char* exe = app_executable();
    if (!exe) return;
    const std::string root = app_root("builder-app-active");
    saved_dashboard(root);
    const std::string ready = root + "/ready", done = root + "/done";
    caliper_builder::acp::RunResult run;
    std::atomic<bool> ended{false};
    std::thread app([&] {
        run = run_app(exe, root, "wait 60; page blueprint; wait 30; touch " + ready + "; wait-file " + done + "; quit",
                      {{caliper_env::kCommandScript, root + "/build.jsonl"}}, {"--api", "--api-port", "0"});
        ended = true;
    });
    for (int i = 0; i < 1800 && !ended && !std::filesystem::exists(ready); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::string before, after;
    bool opened = false;
    if (std::filesystem::exists(ready)) {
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
    app.join();
    INFO("stderr tail: " << run.err.substr(run.err.size() > 4000 ? run.err.size() - 4000 : 0));
    REQUIRE(run.error.ok());
    if (!app_renderer_ready(run.err, run.status.code)) return;
    CHECK(before == "ACTIVE");
    CHECK(opened);
    CHECK(after == "ACTIVE");
    CHECK(run.status.success());
    CHECK(run.err.find("[ui] done") != std::string::npos);
}

#endif
