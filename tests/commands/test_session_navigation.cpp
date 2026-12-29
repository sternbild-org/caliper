// Tests of AppSession navigation and command publication at the host boundary.
#include "app/api/command_gateway.h"
#include "app/api/process_start.h"
#include "app/builder/app_session.h"
#include "app/builder/panel_renderer.h"
#include "core/blueprint/blueprint.h"
#include "core/commands/approval.h"
#include "core/commands/command.h"
#include "core/commands/journal.h"
#include "core/commands/queue.h"
#include "core/commands/registry.h"
#include "core/error.h"
#include "core/events_gen.h"
#include "core/session/events.h"
#include "core/session/resolve.h"
#include "core/session/session.h"
#include "protocol/caliper_codes.gen.h"
#include "protocol/caliper_versions.gen.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "support/app_fixture.h"
#include "support/app_session_fixture.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace cb = caliper_builder;
using nlohmann::json;
using caliper_test::TempDir;
using caliper_test::inv;
using caliper_test::read_text;
using caliper_test::write_text;
using caliper_host::AppSession;
using caliper_host::LaunchOutcome;
using caliper_test::FrameLoop;
using caliper_test::activity_path;
using caliper_test::b64;
using caliper_test::call;
using caliper_test::note_args;
using caliper_test::options;

namespace {
struct FakeRenderer final : caliper_host::PanelRenderSeam {
    std::string panel;
    cb::CommandOutput render_panel(const cb::blueprint::Blueprint&, const cb::PanelData& data, int width, int height) override {
        panel = data.panel;
        return cb::CommandOutput::ok({{"png_base64", "AAAA"}, {"width", width}, {"height", height}});
    }
};

void open_inline(AppSession& app, const TempDir& t, AppSession::Hooks hooks) {
    hooks.run_job = [](const std::string&, std::function<void()> work) {
        work();
        return std::string();
    };
    app.start(options(t.str("ws")), hooks);
    app.ensure_open();
    app.frame();
    REQUIRE_MESSAGE(app.session(), app.open_error());
}
}  // namespace

TEST_CASE("app session: Live Home and page selection keep the session and notify a second client") {
    TempDir t("navigation");
    std::ostringstream err;
    AppSession app;
    auto page = cb::AppPage::Landing;
    app.request_page(cb::AppPage::Live, [&] { page = cb::AppPage::Live; });
    CHECK(page == cb::AppPage::Live);
    AppSession::Hooks hooks;
    hooks.err = &err;
    open_inline(app, t, hooks);
    auto& session = *app.session();
    for (const auto next : {cb::AppPage::Landing, cb::AppPage::Live, cb::AppPage::Blueprint}) {
        const auto cursor = session.events().latest();
        app.request_page(next, [&, next] { page = next; });
        CHECK(page != next);
        auto watch = inv("events.wait", {{"cursor", cursor}, {"session", session.events().session()},
                                         {"kinds", {"window"}}, {"follow", true}}, cb::CommandOrigin::api);
        watch.connection = "observer";
        auto read = session.queue().submit(watch);
        session.queue().drain();
        CHECK(app.session() == &session);
        CHECK(page == next);
        const auto events = read.get().result().at("events");
        REQUIRE(events.size() == 1);
        CHECK(events.front().at("command") == (next == cb::AppPage::Landing ? "window.home" : "window.show"));
    }
    const auto journal = cb::read_journal(session.workspace() + "/journal/commands.jsonl");
    REQUIRE(journal.events.size() == 3);
    CHECK(journal.events[0].name == "window.home");
    CHECK(journal.events[1].name == "window.show");
    CHECK(journal.events[2].name == "window.show");
}

TEST_CASE("app session: only the local attachment receives the complete link") {
    TempDir t("stream-link");
    std::ostringstream err;
    AppSession app;
    AppSession::Hooks hooks;
    hooks.err = &err;
    open_inline(app, t, hooks);
    auto& session = *app.session();
    const auto cursor = session.events().latest();
    const std::string link = "wss://user:private@host.example:9000/live?token=key#fragment";
    const std::string shown = "wss://host.example:9000/live";
    std::string received;
    auto attach = session.submit_window_action(cb::Session::WindowAction::attach, [&, link] {
        received = link;
        return cb::Error{};
    }, link);
    CHECK(received.empty());
    auto watch = inv("events.wait", {{"cursor", cursor}, {"session", session.events().session()},
                                     {"kinds", {"window"}}, {"follow", true}}, cb::CommandOrigin::api);
    watch.connection = "observer";
    auto read = session.queue().submit(watch);
    session.queue().drain();
    REQUIRE(attach.get().ok);
    CHECK(received == link);
    const auto result = read.get();
    REQUIRE(result.ok);
    const auto& events = result.result().at("events");
    REQUIRE(events.size() == 1);
    CHECK(events.front().at("command") == "window.attach");
    CHECK(events.front().at("link") == shown);
    const auto journal = cb::read_journal(session.workspace() + "/journal/commands.jsonl");
    REQUIRE(journal.events.size() == 1);
    CHECK(journal.events.front().name == "window.attach");
    CHECK(journal.events.front().args == json{{"link", shown}});
    CHECK_FALSE(session.invoke(inv("window.attach", {{"link", shown}}, cb::CommandOrigin::api)).ok);
}

TEST_CASE("app session: a pending stream waits for the command job end on the drain") {
    TempDir t("stream-wait");
    const auto path = t.str("input/temperatures.csv");
    write_text(path, "day,temp\n1,10\n2,11\n");
    std::ostringstream err;
    AppSession app;
    AppSession::Hooks hooks;
    hooks.err = &err;
    open_inline(app, t, hooks);
    REQUIRE(app.ready_for_stream());
    auto& s = *app.session();
    auto& queue = s.queue();
    auto receipt = queue.submit(inv("data.import", {{"paths", {path}}, {"run", false}}));
    REQUIRE(queue.drain(1) == 1);
    const auto accepted = receipt.get();
    REQUIRE_MESSAGE(accepted.ok, accepted.error.message);
    REQUIRE_FALSE(app.ready_for_stream());
    const auto cursor = s.events().latest();
    queue.wait_for_work();
    CHECK_FALSE(app.ready_for_stream());  // The worker posted its reply. The drain still owns the end.
    app.frame();
    while (!app.ready_for_stream()) {
        queue.wait_for_work();
        app.frame();
    }
    auto watch = inv("events.wait", {{"cursor", cursor}, {"session", s.events().session()},
                                     {"job", accepted.result().at("job")}, {"follow", true}}, cb::CommandOrigin::api);
    watch.connection = "observer";
    auto read = queue.submit(std::move(watch));
    app.frame();
    const auto result = read.get();
    REQUIRE_MESSAGE(result.ok, result.error.message);
    const auto& events = result.result().at("events");
    REQUIRE_FALSE(events.empty());
    CHECK(events.back().at("state") == "done");
    CHECK_FALSE(events.back().contains("result"));
    const auto journal = cb::read_journal(s.workspace() + "/journal/commands.jsonl");
    REQUIRE(journal.events.size() == 1);
    CHECK(journal.events.front().name == "data.import");
    CHECK(journal.events.front().ok);
}

TEST_CASE("app session: a window launch reaches Caliper App on the drain and the next frame reaches another client") {
    TempDir t("window-launch");
    std::string shown;
    std::ostringstream err;
    AppSession app;
    AppSession::Hooks hooks;
    hooks.err = &err;
    hooks.launch = [&](const std::string& id, const caliper_api::CommandSource& caller) {
        CHECK(caller.origin == "ui");
        shown = id;
        return LaunchOutcome{200, json{{"id", id}, {"version", "1.0.0"}, {"status", "ACTIVE"},
                                      {"already_open", false}}.dump(), {}};
    };
    open_inline(app, t, hooks);
    auto& s = *app.session();
    const auto cursor = s.events().latest();
    auto launch = s.queue().submit(caliper_host::instrument_command("app.launch", "dev.example.one", {"ui"}));
    CHECK(shown.empty());
    app.frame();
    REQUIRE(launch.get().ok);
    REQUIRE(shown == "dev.example.one");
    s.events().publish_frame({cb::AppPage::Instrument, s.workspace(), shown, false, {}, {}});

    auto watch = inv("events.wait", {{"cursor", cursor}, {"session", s.events().session()},
                                     {"kinds", {"app"}}, {"follow", true}}, cb::CommandOrigin::api);
    watch.connection = "observer";
    auto read = s.queue().submit(std::move(watch));
    app.frame();
    const auto result = read.get();
    REQUIRE_MESSAGE(result.ok, result.error.message);
    const auto& events = result.result().at("events");
    REQUIRE(events.size() == 1);
    CHECK(events.front().at("instrument") == shown);
    CHECK(events.front().at("page") == "instrument");
    const auto journal = cb::read_journal(s.workspace() + "/journal/commands.jsonl");
    REQUIRE(journal.events.size() == 1);
    CHECK(journal.events.front().name == "app.launch");
    CHECK(journal.events.front().origin == cb::CommandOrigin::ui);
    CHECK(journal.events.front().args.at("id") == shown);
    CHECK(journal.events.front().ok);
}

TEST_CASE("app.launch reports a failed manifest and keeps the general refusal for a missing binary") {
    TempDir t("launch-manifest");
    caliper_host::InstrumentLoader loader(caliper_host::host_caps(), t.str("data"));
    // Only the reader can reject a value above the uint32_t epoch field.
    std::string epoch, expected;
    SUBCASE("invalid epoch") {
        epoch = "4294967296";
        expected = caliper_codes::kInstrumentBadManifest;
    }
    SUBCASE("valid manifest without a binary") {
        epoch = "1";
        expected = caliper_codes::kAppLaunchRefused;
    }
    write_text(t.str("example.caliper.toml"),
               std::string("[instrument]\nid='a.b'\nname='A'\nversion='1.0.0'\n[compat]\nabi_epoch=") + epoch);
    REQUIRE(loader.scan(t.path.string()) == 1);
    // A failed parse has no trusted ID. Select the scanned entry by index.
    if (expected == caliper_codes::kInstrumentBadManifest) CHECK(loader.find("a.b") < 0);
    AppSession app;
    AppSession::Hooks hooks;
    hooks.started_library = [&](const std::string&) {
        return caliper_host::started_library(loader.at(0), false);
    };
    hooks.launch = [&](const std::string&, const caliper_api::CommandSource&) {
        auto outcome = caliper_host::launch_library(loader, 0, false, [] { return false; });
        CHECK(outcome.status == 409);
        CHECK(outcome.code == expected);
        return outcome;
    };
    open_inline(app, t, hooks);
    caliper_api::CommandRequest request;
    request.id = "api-1";
    request.name = "app.launch";
    request.origin = "api";
    request.args = R"({"id":"a.b"})";
    auto reply = app.command_gateway()->submit(std::move(request));
    app.frame();
    REQUIRE(reply->ready());
    const auto result = json::parse(reply->envelope());
    REQUIRE(result.at("ok") == false);
    CHECK(result.at("error").at("code") == expected);
    CHECK(result.at("error").at("message").get<std::string>().find(loader.at(0).status_text) != std::string::npos);
}

TEST_CASE("app session: the host serves app.info, app.instruments, app.launch, capture.frame and panel.render") {
    TempDir t("host");
    FrameLoop loop;
    AppSession::Hooks h;
    h.info_json = [] {
        return std::string(R"({"abi_epoch":)" CALIPER_VERSION_ABI_EPOCH_STR
                           R"(,"host":"0.6.0","libtorch":null,"sdk":")" CALIPER_VERSION_SDK_VERSION
                           R"(","services":["caliper.log.v1"],"ui_stack":null,"version":")" CALIPER_VERSION_PRODUCT R"("})");
    };
    h.instruments_json = [] {
        return std::string(R"({"instruments":[{"status":"READY","id":"dev.example.one","version":"1.0.0",)"
                           R"("folder":"/x","reason":""}]})");
    };
    h.launch = [](const std::string& id, const caliper_api::CommandSource&) -> LaunchOutcome {
        if (id == "dev.example.one")
            return {200, R"({"id":"dev.example.one","version":"1.0.0","status":"ACTIVE","already_open":false})", ""};
        if (id == "dev.example.bad") return {409, "dev.example.bad cannot be launched (REFUSED): too new", "app.launch_refused"};
        return {404, "no instrument with the id " + id, "app.instrument_not_found"};
    };
    h.started_library = [](const std::string& id) {
        return id == "dev.example.one" ? std::optional<std::string>("/x/libone.so") : std::nullopt;
    };
    loop.run(options(t.str("ws")), h);
    cb::Session& s = loop.open();

    const cb::CommandResult info = call(s, inv("app.info"));
    REQUIRE(info.ok);
    CHECK(info.result()["host"] == "0.6.0");
    CHECK(info.result()["libtorch"].is_null());
    const cb::CommandResult instruments = call(s, inv("app.instruments"));
    REQUIRE(instruments.ok);
    CHECK(instruments.result()["instruments"][0]["id"] == "dev.example.one");
    const cb::CommandResult launched = call(s, inv("app.launch", {{"id", "dev.example.one"}}));
    REQUIRE(launched.ok);
    CHECK(launched.result()["status"] == "ACTIVE");
    const cb::CommandResult refused = call(s, inv("app.launch", {{"id", "dev.example.bad"}}));
    CHECK(refused.error.code == "app.launch_refused");
    CHECK(refused.error.message.find("too new") != std::string::npos);
    CHECK(refused.error.where == "args.id");
    CHECK(call(s, inv("app.launch", {{"id", "dev.example.none"}})).error.code == "app.instrument_not_found");
    // From an agent, only the instrument whose library the launch starts needs a card.
    CHECK(call(s, inv("app.launch", {{"id", "dev.example.one"}}, cb::CommandOrigin::mcp)).error.code ==
          "command.needs_approval");
    CHECK(call(s, inv("app.launch", {{"id", "dev.example.bad"}}, cb::CommandOrigin::mcp)).error.code == "app.launch_refused");

    // capture.frame waits for the read-back of the next frame.
    const cb::CommandResult frame = call(s, inv("capture.frame"));
    REQUIRE_MESSAGE(frame.ok, frame.error.message);
    REQUIRE(frame.deferred);
    const auto image = cb::command_result_value(frame);
    CHECK(image["png_base64"] == b64("PNG:4x2"));
    CHECK(image["width"] == 4);
    CHECK(image["height"] == 2);
    CHECK(loop.capture_requests == 1);

    // panel.render: command.not_available until the blueprint runtime gives a renderer.
    REQUIRE(call(s, inv("blueprint.new", {{"title", "Demo"}})).ok);
    REQUIRE(call(s, inv("panel.create", note_args())).ok);
    const cb::CommandResult none = call(s, inv("panel.render", {{"id", "note"}}));
    CHECK(none.error.code == "command.not_available");
    CHECK(none.error.message.find("blueprint runtime") != std::string::npos);
    CHECK(call(s, inv("panel.render", {{"id", "missing"}})).error.code == "panel.not_found");
    auto fake = std::make_shared<FakeRenderer>();
    loop.session.set_panel_renderer(fake);
    const cb::CommandResult drawn = call(s, inv("panel.render", {{"id", "note"}, {"width", 320}, {"height", 200}}));
    REQUIRE(drawn.ok);
    CHECK(drawn.result()["width"] == 320);
    CHECK(fake->panel == "note");
    loop.session.set_panel_renderer(nullptr);
    CHECK(call(s, inv("panel.render", {{"id", "note"}})).error.code == "command.not_available");
}

TEST_CASE("app session: one Activity line per journaled command, with its origin and its error") {
    TempDir t("activity");
    FrameLoop loop;
    loop.run(options(t.str("ws")));
    cb::Session& s = loop.open();
    const json note = note_args();
    REQUIRE(call(s, inv("blueprint.new", {{"title", "Demo"}})).ok);
    json dry = note;
    dry["dry_run"] = true;
    REQUIRE(call(s, inv("panel.create", dry, cb::CommandOrigin::mcp)).ok);   // a preview: no line
    // From api, whose blueprint edits are not reviewed, so the edit runs at once.
    REQUIRE(call(s, inv("panel.create", note, cb::CommandOrigin::api)).ok);
    CHECK(call(s, inv("panel.create", note, cb::CommandOrigin::agent)).error.code == "panel.exists");
    REQUIRE(call(s, inv("blueprint.get")).ok);   // a read: no line
    REQUIRE(call(s, inv("history.undo")).ok);
    // The lines reach the Activity pane at the frame after the command.
    loop.wait_until([&] { return loop.lines().size() >= 5; });
    loop.finish();
    const auto lines = loop.lines();
    REQUIRE(lines.size() == 5);
    CHECK(lines[0] == std::array<std::string, 3>{"workspace", activity_path(t.str("ws")), "--workspace"});
    CHECK(lines[1] == std::array<std::string, 3>{"ui command", "blueprint.new", ""});
    CHECK(lines[2] == std::array<std::string, 3>{"api command", "panel.create", ""});
    CHECK(lines[3] == std::array<std::string, 3>{"agent command", "panel.create", "panel.exists"});
    CHECK(lines[4] == std::array<std::string, 3>{"ui command", "history.undo", ""});
    const std::string err = loop.err.str();
    CHECK(err.find("[session] command blueprint.new (ui)\n") != std::string::npos);
    CHECK(err.find("[session] command panel.create (agent): panel.exists\n") != std::string::npos);
}

// A command of the person's own that succeeded, from the "ui" origin, goes to
// log_own, which the start screen's status bar skips; its failure and the other
// origins go to log, so an error always shows. Without log_own every line goes
// to log (the test above).
TEST_CASE("app session: the journal line of a command from the ui origin goes to log_own, and its failure to log") {
    TempDir t("own");
    std::mutex m;
    std::vector<std::array<std::string, 3>> own;
    auto own_lines = [&] {
        std::lock_guard<std::mutex> lock(m);
        return own;
    };
    FrameLoop loop;
    AppSession::Hooks h;
    h.log_own = [&](const std::string& e, const std::string& ob, const std::string& d) {
        std::lock_guard<std::mutex> lock(m);
        own.push_back({e, ob, d});
    };
    loop.run(options(t.str("ws")), h);
    cb::Session& s = loop.open();
    const json note = note_args();
    REQUIRE(call(s, inv("blueprint.new", {{"title", "Demo"}})).ok);
    REQUIRE(call(s, inv("panel.create", note, cb::CommandOrigin::api)).ok);
    CHECK(call(s, inv("panel.create", note)).error.code == "panel.exists");   // the person's own, failed
    loop.wait_until([&] { return !own_lines().empty() && loop.lines().size() >= 3; });
    loop.finish();
    const auto mine = own_lines();
    REQUIRE(mine.size() == 1);
    CHECK(mine[0] == std::array<std::string, 3>{"ui command", "blueprint.new", ""});
    const auto lines = loop.lines();
    REQUIRE(lines.size() == 3);
    CHECK(lines[0][0] == "workspace");
    CHECK(lines[1] == std::array<std::string, 3>{"api command", "panel.create", ""});
    CHECK(lines[2] == std::array<std::string, 3>{"ui command", "panel.create", "panel.exists"});
}

TEST_CASE("app session: the command script runs through the queue and writes each result") {
    TempDir t("script");
    write_text(t.str("script.jsonl"),
               "# a demo\n"
               "{\"name\": \"blueprint.new\", \"args\": {\"title\": \"Demo\"}}\n"
               "\n"
               "not json\n"
               // An agent's blueprint edit is reviewed: approved by the script...
               "{\"name\": \"panel.create\", \"origin\": \"mcp\", \"approve\": true, \"args\": {\"id\": \"note\", "
               "\"primitive\": \"text\", \"options\": {\"text\": \"a note\"}}}\n"
               // ...or left pending, and the script goes on.
               "{\"name\": \"panel.create\", \"origin\": \"mcp\", \"args\": {\"id\": \"note2\", "
               "\"primitive\": \"text\", \"options\": {\"text\": \"another\"}}}\n"
               "{\"name\": \"capture.frame\"}\n");
    FrameLoop loop;
    AppSession::Options o = options(t.str("ws"));
    o.script = t.str("script.jsonl");
    o.results = t.str("results.jsonl");
    loop.run(o);
    CHECK(loop.session.script_running());
    loop.wait_until([&] { return !loop.session.script_running(); });
    CHECK_FALSE(loop.session.script_running());
    loop.finish();

    std::vector<json> results;
    std::istringstream in(read_text(t.str("results.jsonl")));
    for (std::string line; std::getline(in, line);) results.push_back(json::parse(line));
    REQUIRE(results.size() == 6);
    CHECK(results[0]["line"] == 2);
    CHECK(results[0]["name"] == "blueprint.new");
    CHECK(results[0]["ok"] == true);
    CHECK(results[1]["line"] == 4);
    CHECK(results[1]["error"]["code"] == "command.invalid_invocation");
    CHECK(results[2]["name"] == "panel.create");
    CHECK(results[2]["ok"] == true);
    CHECK(results[2]["approved"].get<std::string>().rfind("ap-", 0) == 0);
    CHECK(results[3]["name"] == "panel.create");
    CHECK(results[3]["error"]["code"] == "command.needs_approval");
    CHECK(results[3]["error"]["approval"].get<std::string>().rfind("ap-", 0) == 0);
    CHECK(results[4]["name"] == "capture.frame");
    CHECK(results[4]["result"]["png_base64"] == b64("PNG:4x2"));
    CHECK(results[5] == json{{"done", true}, {"commands", 5}, {"failed", 2}});
    const auto read = cb::read_journal(t.str("ws") + "/journal/commands.jsonl");
    REQUIRE(read.events.size() >= 2);
    CHECK(read.events[1].name == "panel.create");
    CHECK(read.events[1].origin == cb::CommandOrigin::mcp);
    CHECK(read.events[1].ok);
    CHECK(loop.err.str().find("[session] script done: 5 commands, 2 failed") != std::string::npos);
}

TEST_CASE("app session: an agent's blueprint edit is held with its diff in the pending list and runs on approval") {
    TempDir t("review");
    FrameLoop loop;
    loop.run(options(t.str("ws")));
    cb::Session& s = loop.open();
    REQUIRE(call(s, inv("blueprint.new", {{"title", "Demo"}})).ok);
    const auto gateway = loop.session.command_gateway();
    REQUIRE(gateway);

    // From mcp, reviewed by default: the edit waits for the person.
    auto held = s.queue().submit(
        inv("panel.create", note_args(),
            cb::CommandOrigin::mcp));
    const auto request = held.get();
    REQUIRE(request.error.code == "command.needs_approval");
    const auto& id = request.approval;
    const auto approvals = s.registry().pending_approvals();
    REQUIRE(approvals.size() == 1);
    CHECK(approvals.front().approval == id);
    const json pending = cb::pending_approval_to_json(approvals.front());
    INFO(pending.dump());
    CHECK(pending["invocation"]["name"] == "panel.create");
    REQUIRE(pending["review"].is_object());
    const std::string diff = pending["review"]["diff"].get<std::string>();
    CHECK(diff.find("+id = \"note\"") != std::string::npos);
    CHECK(s.open_blueprint()->blueprint.panels.empty());

    // GET /v0/approvals/{id} gives the same review, read from the pending
    // approvals at the end of a frame. The frame of the command can still run.
    const uint64_t frame = loop.frames;
    loop.wait_until([&] { return loop.frames > frame; });
    const json looked = json::parse(gateway->approval_json(id));
    CHECK(looked["state"] == "pending");
    CHECK(looked["name"] == "panel.create");
    CHECK(looked["origin"] == "mcp");
    CHECK(looked["review"]["diff"] == diff);

    // Approved, it runs as it was shown.
    REQUIRE(s.queue().approve(id).get().ok);
    REQUIRE(s.queue().approval_outcome(id));
    CHECK(s.queue().approval_outcome(id)->ok);
    CHECK(s.open_blueprint()->blueprint.panels.size() == 1);
    CHECK(json::parse(gateway->approval_json(id))["state"] == "decided");
}

// The command script may claim the ui origin and approve what waits, so the
// app runs it only where CALIPER_TEST_APPROVALS works: hidden, or in caliper
// shot. No test opens a visible window, so the gate is checked where it is
// decided, in app_session_options().
TEST_CASE("app session: the command script runs only in the hidden app or caliper shot, never in a visible app") {
    std::string refused;
    // A visible app: refused whole, with the reason.
    AppSession::Options visible;
    visible.script = "script.jsonl";
    visible.results = "results.jsonl";
    caliper_host::gate_command_script(&visible, /*scripts_allowed=*/false, &refused);
    CHECK(visible.script.empty());
    CHECK(visible.results.empty());
    CHECK(refused.find("--hidden") != std::string::npos);
    // The hidden app and caliper shot run it.
    refused.clear();
    AppSession::Options hidden;
    hidden.script = "script.jsonl";
    hidden.results = "results.jsonl";
    caliper_host::gate_command_script(&hidden, /*scripts_allowed=*/true, &refused);
    CHECK(hidden.script == "script.jsonl");
    CHECK(hidden.results == "results.jsonl");
    CHECK(refused.empty());
    // Without a script there is nothing to refuse.
    AppSession::Options none;
    caliper_host::gate_command_script(&none, false, &refused);
    CHECK(refused.empty());
}
