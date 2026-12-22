#include "../hub_peers.h"
#include "../../support/platform/test_proc_posix.h"
#  include <mach/mach.h>

size_t rss_bytes() {
    mach_task_basic_info info{};
    mach_msg_type_number_t n = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info, &n) == KERN_SUCCESS)
        return (size_t)info.resident_size;
    return 0;
}
// ============================================================================
// The Caliper app as a 3.1 viewer through the hub: the real app, its window
// never shown (--hidden), attached at start with --url, its live page's run
// bar clicked and a view shift-dragged by scripted ImGui input (CALIPER_TEST_UI,
// live/live_ui_driver.h). The fake script answers like one that calls a
// checkpoint. With --allow-control the clicks pause it, set "lr" and run
// "save", and the page logs the state the script echoes; without it the bar
// is off and nothing reaches the script, while a selection still does.

namespace {

namespace fs = std::filesystem;

struct AppRun {
    bool ran = false;                 // false: no GPU, skipped
    std::string text;                 // the app's output
    std::vector<wire::Control> controls;
    std::vector<wire::Event> events;
    int64_t bar_running_at = -1;      // the fake script's step when the page's bar first showed "running..."
    int64_t paused_at = -1;           // the step at which a pause or step stopped it
};

AppRun run_hidden_app(const char* exe, bool allow_control, const std::string& ui) {
    AppRun out;
    HubOptions o;
    o.allow_control = allow_control;
    HubRunner h(o);
    World w;
    auto caps = kProducer31;
    if (allow_control) caps.push_back(CALIPER_NET_CAP_TEXT_PARAMS);
    auto p = producer(w, h, "clp-app", 4242, 1763200000000ull, caps, true);
    // As caliper.step(step) does: the first checkpoint says running at step 0,
    // and no CONTROLS follows while the loop runs on (the step in CONTROLS is
    // that of the last change of state).
    int64_t step = 0, state_step = 0;
    p->send_controls(CALIPER_NET_RUN_RUNNING, 0.001, state_step, allow_control ? kToken : "");
    const fs::path dir = caliper_test::unique_temp_path(std::string("caliper-app-live-") + (allow_control ? "a" : "b"));
    fs::remove_all(dir);
    fs::create_directories(dir / "data");
    fs::create_directories(dir / "user");
    // Exercise the private route once and keep the direct link in the other run.
    std::optional<std::string> input;
    if (allow_control)
        input = "http://127.0.0.1:" + std::to_string(h.port()) + "/private_path_fixture?token=" +
                kToken + "&session=clp-app\r\n";
    Proc app;
    REQUIRE(app.start(exe, {"--hidden", "--url", input ? "-" : h.url(), "--api", "--api-port", "0"},
                      {"CALIPER_DATA_DIR=" + (dir / "data").string(), "CALIPER_USER_INSTRUMENTS_DIR=" + (dir / "user").string(),
                       "CALIPER_WINDOW_SIZE=1280x800", "CALIPER_TEST_UI=" + ui}, input));
    std::string state = CALIPER_NET_RUN_RUNNING;
    double lr = 0.001;
    size_t controls_seen = 0, events_seen = 0;
    float fill = 0.0f;
    auto last_snap = std::chrono::steady_clock::now();   // paces the fake producer's data, not a limit
    // Ends at the end of the UI script, at a renderer other than Metal, or at the exit of the app.
    for (;;) {
        w.once();
        app.read_some(2);
        if (app.text.find("[ui] done") != std::string::npos || app.text.find("[ui] stopped") != std::string::npos)
            break;
        if (app.eof) break;
        // A renderer other than Metal (its whole line read): the run is skipped.
        if (const size_t r = app.text.find("[renderer] "); r != std::string::npos &&
            app.text.find('\n', r) != std::string::npos && app.text.find("[renderer] metal") == std::string::npos)
            break;
        if (app.exited()) break;
        if (std::chrono::steady_clock::now() - last_snap > std::chrono::milliseconds(50)) {
            p->snapshot(fill += 0.01f);
            p->append({fill});
            last_snap = std::chrono::steady_clock::now();
            if (state == CALIPER_NET_RUN_RUNNING) ++step;
        }
        if (out.bar_running_at < 0 && app.text.find("[ui] bar shows 'running") != std::string::npos)
            out.bar_running_at = step;
        // As a script at its checkpoint: apply what was accepted, say so in CONTROLS.
        for (; controls_seen < p->controls_in.size(); ++controls_seen) {
            const wire::Control& c = p->controls_in[controls_seen];
            if (c.op == CALIPER_NET_OP_PAUSE || c.op == CALIPER_NET_OP_STEP) {
                state = CALIPER_NET_RUN_PAUSED;
                state_step = out.paused_at = step;
            } else if (c.op == CALIPER_NET_OP_RESUME) {
                state = CALIPER_NET_RUN_RUNNING;
                state_step = step;
            } else if (c.op == CALIPER_NET_OP_SET) {
                lr = std::min(0.1, c.value.as_double());
            } else if (c.op == CALIPER_NET_OP_RUN) {
                p->queued_runs.clear();
                p->finish_run(c.request_id, "saved at step 7");
            }
            p->send_controls(state.c_str(), lr, state_step);
        }
        // A selection made in a view: every viewer gets it, with details.
        for (; events_seen < p->events.size(); ++events_seen) {
            const wire::Event& e = p->events[events_seen];
            const Json* space = e.detail.find("space");
            if (e.type != "select" || !space) continue;
            wire::Selection sel;
            sel.space = space->as_string();
            sel.view = e.view;
            Json ids = Json::array(), rows = Json::array();
            for (const Json& x : e.detail.find("items")->items()) {
                sel.items.push(x);
                if (ids.size() < CALIPER_NET_MAX_DETAIL_ITEMS) {
                    ids.push(x);
                    Json row = Json::array();
                    row.push(x.as_double() * 0.25);
                    rows.push(row);
                }
            }
            Json fields = Json::array();
            fields.push("score");
            sel.details = obj({{"fields", fields}, {"items", ids}, {"values", rows}});
            p->send(sel);
        }
    }
    out.ran = app.text.find("[renderer] metal") != std::string::npos;
    if (!app.exited()) {
        app.stop();
        const int code = app.wait();
        CHECK_MESSAGE(code == 0, "exit " << code << ", signal " << (WIFSIGNALED(app.status) ? WTERMSIG(app.status) : 0)
                                         << "\n" << app.text);
    }
    out.text = app.text;
    if (input) {
        CHECK(out.text.find(kToken) == std::string::npos);
        CHECK(out.text.find("private_path_fixture") == std::string::npos);
    }
    out.controls = p->controls_in;
    out.events = p->events;
    fs::remove_all(dir);
    // Exit 2 means the CLI refused the input before the renderer could start.
    if (input && app.status != -1 && WIFEXITED(app.status))
        REQUIRE_MESSAGE(WEXITSTATUS(app.status) != 2, "the app refused the valid stream link on stdin");
    return out;
}

bool has(const std::string& text, const std::string& needle) { return text.find(needle) != std::string::npos; }

}  // namespace

TEST_CASE("app: the hidden app's run bar controls a script through a hub with --allow-control; without it only "
          "selections go") {
    const char* exe = std::getenv("CALIPER_TEST_CALIPER_EXE");
    if (!exe || !*exe) {
        MESSAGE("CALIPER_TEST_CALIPER_EXE is not set: run the ctest entry caliper_app_live_controls");
        return;
    }
    // The bar while the fake script runs on past the step 0 of its only
    // CONTROLS, and once it is paused.
    AppRun a = run_hidden_app(exe, true,
                              "state running; wait 30; bar running; click pause; state paused; bar paused; "
                              "set lr 0.02; wait 10; click action:save; wait 30; select heat; selected samples");
    if (!a.ran) {
        const char* require = std::getenv("CALIPER_REQUIRE_GPU");
        REQUIRE_MESSAGE(!(require && std::string(require) == "1"), a.text);
        MESSAGE("caliper --hidden --url: run skipped: no GPU (no Metal device)");
        return;
    }
    INFO(a.text);
    CHECK(has(a.text, "[hidden] the window is not shown (visible 0, focused 0, background policy 1"));
    CHECK(has(a.text, "[ui] done"));
    REQUIRE(a.controls.size() == 3);
    CHECK(a.controls[0].op == "pause");
    CHECK(a.controls[1].op == "set");
    CHECK(a.controls[1].value.as_double() == doctest::Approx(0.02));
    CHECK(a.controls[2].op == "run");
    CHECK(*a.controls[2].name == "save");
    // The bar says running, without the step of the state's change, while the
    // script is past it, and names the step at which the run is paused.
    CHECK(has(a.text, "[ui] bar shows 'running'\n"));
    CHECK(a.bar_running_at > 0);
    REQUIRE(a.paused_at > 0);
    CHECK(has(a.text, "[ui] bar shows 'paused at step " + std::to_string(a.paused_at) + "'\n"));
    // The page shows what the script echoed.
    CHECK(has(a.text, "[live] controls on"));
    CHECK(has(a.text, "[live] control update (private)"));
    CHECK(has(a.text, "[live] param prompt pending next prompt"));
    CHECK(has(a.text, "[live] run paused"));
    CHECK(has(a.text, "[live] param lr = 0.02"));
    CHECK(has(a.text, "[live] save: saved at step 7"));
    CHECK(has(a.text, "[live] selection samples: "));
    CHECK(has(a.text, "with details"));
    const wire::Event* sel = nullptr;
    for (const auto& e : a.events)
        if (e.type == "select" && e.view == "heat") sel = &e;
    REQUIRE(sel != nullptr);
    CHECK(sel->detail.find("space")->as_string() == "samples");
    CHECK(sel->detail.find("items")->size() >= 1);

    AppRun b = run_hidden_app(exe, false,
                              "state running; click pause; wait 20; click step; wait 20; click action:save; "
                              "wait 20; select heat; selected samples");
    INFO(b.text);
    REQUIRE(b.ran);
    CHECK(has(b.text, "[ui] done"));
    CHECK(b.controls.empty());
    CHECK(has(b.text, "[live] controls off: the server does not let this viewer control"));
    CHECK_FALSE(has(b.text, "[live] run paused"));
    CHECK(has(b.text, "[live] selection samples: "));
    bool selected = false;
    for (const auto& e : b.events) selected = selected || (e.type == "select" && e.detail.find("space"));
    CHECK(selected);
}
