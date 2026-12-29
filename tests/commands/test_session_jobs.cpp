// Tests of AppSession frame commands, workspace jobs and session lifetime.
#include "app/api/command_gateway.h"
#include "app/builder/app_session.h"
#include "app/builder/workspace_events.h"
#include "core/blueprint/blueprint.h"
#include "core/commands/command.h"
#include "core/commands/journal.h"
#include "core/commands/queue.h"
#include "core/commands/registry.h"
#include "core/end.h"
#include "core/events_gen.h"
#include "core/jobs/job_system.h"
#include "core/session/event.h"
#include "core/session/events.h"
#include "core/session/frame_snapshot.h"
#include "core/session/page_snapshot.h"
#include "core/session/session.h"
#include "core/workspace/workspace_files.h"
#include "runtime/instrument_host/host_services.h"
#include "runtime/interface_engine/luau_checks.h"
#include "support/app_fixture.h"
#include "support/app_session_fixture.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace cb = caliper_builder;
namespace fs = std::filesystem;
using nlohmann::json;
using caliper_test::TempDir;
using caliper_test::inv;
using caliper_test::read_text;
using caliper_test::write_text;
using caliper_host::AppSession;
using caliper_test::FrameLoop;
using caliper_test::activity_path;
using caliper_test::b64;
using caliper_test::call;
using caliper_test::note_args;
using caliper_test::options;
using namespace std::chrono_literals;

namespace {

cb::CommandDescriptor toy(const std::string& name, bool frame_thread) {
    cb::CommandDescriptor d;
    d.name = name;
    d.brief = "Runs a test command.";
    d.summary = "A test command.";
    d.args = json::parse(R"({"type": "object", "properties": {"n": {"type": "integer"}}})");
    d.result = json::parse(R"({"type": "object"})");
    d.frame_thread = frame_thread;
    return d;
}

// A workspace with the job system, the event stream and the close hooks of Caliper App. A case acts as the
// instrument process: the service server makes the same calls for each status of a job, and one more call when the
// process ends. A status that the case does not make yet is a held status.
struct HostWorkspace {
    TempDir temp;
    caliper_host::JobSystem& jobs = caliper_host::host_job_system();
    caliper_host::WorkspaceEvents events;
    AppSession app;
    bool local_worker = false;
    std::vector<std::string> stopped;

    explicit HostWorkspace(const std::string& name) : temp(name) {
        events.start();
        AppSession::Hooks hooks;
        hooks.run_job = [](const auto&, auto work) { work(); return std::string(); };
        hooks.stop_workers = [this] { jobs.cancel_all(); };
        hooks.workers_pending = [this] { return local_worker || jobs.workers_pending(); };
        hooks.stop_instrument = [this](const std::string& id) {
            stopped.push_back(id);
            return true;
        };
        auto opt = options(temp.str("ws"));
        opt.events = events.ring;
        app.start(std::move(opt), std::move(hooks));
        app.ensure_open();
        app.frame();
        REQUIRE(app.session());
    }

    ~HostWorkspace() {
        // A failed case can leave a job that no process will end.
        local_worker = false;
        for (const auto& job : jobs.views()) jobs.disconnect_remote_view(job.id);
        app.close();
        jobs.cancel_all_and_join();
        jobs.clear_finished();
    }

    static caliper_host::JobSystem::JobView running_job() {
        caliper_host::JobSystem::JobView job;
        job.label = "train";
        job.running = true;
        return job;
    }

    // What a client reads that follows the job from its start.
    cb::CommandResult follow(std::uint64_t job, std::uint64_t cursor) {
        auto call = inv("events.wait", {{"job", job}, {"cursor", cursor}, {"session", events.ring->session()}, {"follow", true}});
        return cb::wait_for_events(app.session()->queue(), *events.ring, std::move(call));
    }

    bool session_ended() const { return !events.ring->read(0, {{cb::EventKind::session}}, 1).events.empty(); }
};

}  // namespace

TEST_CASE("app session: commands from another thread run on the frame thread, in order, a few per frame") {
    TempDir t("order");
    FrameLoop loop;
    AppSession::Options o = options(t.str("ws"));
    o.max_per_frame = 1;  // Separate consecutive commands without a dependency on the speed of a handler.
    loop.run(o);
    cb::Session& s = loop.open();

    std::mutex m;
    std::vector<std::pair<int, uint64_t>> runs;   // (n, the frame it ran in)
    std::vector<std::thread::id> threads;
    REQUIRE(s.registry().add(toy("toy.ordered", true), [&](const cb::CommandContext& ctx) {
                             std::lock_guard<std::mutex> lock(m);
                             runs.emplace_back(ctx.invocation.args.value("n", -1), loop.frames.load());
                             threads.push_back(std::this_thread::get_id());
                             return cb::CommandOutput::ok({});
                         }).ok());
    std::vector<std::future<cb::CommandResult>> futures;
    for (int n = 0; n < 20; ++n) futures.push_back(s.queue().submit(inv("toy.ordered", {{"n", n}})));
    for (auto& f : futures) {
        f.wait();
        CHECK(f.get().ok);
    }
    loop.finish();
    REQUIRE(runs.size() == 20);
    for (size_t i = 0; i < runs.size(); ++i) {
        CHECK(runs[i].first == (int)i);   // in submission order
        CHECK(threads[i] == loop.frame_id);
        if (i) CHECK(runs[i - 1].second < runs[i].second);
    }
}

TEST_CASE("app session: a file job leaves the frame free for edits and preserves the newer draft") {
    TempDir t("save-during-edit");
    FrameLoop loop;
    loop.run(options(t.str("ws")));
    auto& session = loop.open();
    REQUIRE(call(session, inv("blueprint.new", {{"title", "Draft"}})).ok);
    std::future<cb::CommandResult> saved;
    {
        std::error_code ec;
        caliper_workspace::WorkspaceLock held(session.workspace(), ec);
        REQUIRE_FALSE(ec);
        saved = session.queue().submit_following(inv("instrument.save", {{"id", "draft"}}));
        REQUIRE(call(session, inv("panel.create", note_args("A later edit"))).ok);
        const auto scan = call(session, inv("events.wait", {{"snapshot", true}, {"kinds", {"job"}}}));
        REQUIRE(scan.ok);
        const auto& entries = scan.result().at("events");
        REQUIRE_FALSE(entries.empty());
        CHECK(entries.back().at("command") == "instrument.save");
        CHECK_FALSE(entries.back().contains("result"));
    }
    REQUIRE(saved.get().ok);
    const auto current = session.open_blueprint();
    REQUIRE(current);
    CHECK(current->dirty);
    CHECK(current->blueprint.find_panel("note") != nullptr);
    loop.finish();
}

TEST_CASE("app session: a refused worker refuses a workspace open and lets the session close") {
    TempDir t("refused-workspace");
    const std::string workspace = t.str("ws");
    FrameLoop loop;
    loop.close_jobs();
    loop.run(options(workspace));

    CHECK(loop.open_wait() == nullptr);
    CHECK_FALSE(loop.session.opening());
    CHECK(loop.session.open_error().find("The job system is closed.") != std::string::npos);
    CHECK_FALSE(fs::exists(workspace));
    loop.finish();

    FrameLoop next;
    next.run(options(workspace));
    CHECK(call(next.open(), inv("blueprint.new", {{"title", "Recovered"}})).ok);
    next.finish();
}

TEST_CASE("the frame barrier releases the next edit while the transport encodes the original pixels") {
    TempDir temp("capture-encode");
    AppSession app;
    AppSession::Hooks hooks;
    const auto frame_thread = std::this_thread::get_id();
    std::promise<void> started, release;
    std::atomic<int> encodes{0};
    bool armed = false;
    hooks.request_capture = [&](auto) { armed = true; };
    hooks.run_job = [](const auto&, auto work) { work(); return std::string(); };
    hooks.encode_png = [&](const uint8_t* pixels, uint32_t w, uint32_t h, std::string* png) {
        ++encodes;
        if (std::this_thread::get_id() == frame_thread) return false;
        started.set_value();
        release.get_future().wait();
        if (w != 1 || h != 1) return false;
        png->assign(reinterpret_cast<const char*>(pixels), 4);
        return true;
    };
    auto opt = options(temp.str("ws"));
    opt.max_per_frame = 1;
    app.start(std::move(opt), std::move(hooks));
    app.ensure_open();
    app.frame();
    REQUIRE(app.session());
    auto& session = *app.session();
    auto first = session.queue().submit(inv("blueprint.new"));
    auto capture = session.queue().submit(inv("capture.frame"));
    auto next = session.queue().submit(inv("panel.create", note_args()));
    app.frame();
    REQUIRE(first.get().ok);
    app.frame();
    REQUIRE(armed);
    CHECK(session.open_blueprint()->blueprint.panels.empty());
    CHECK(encodes == 0);
    app.capture_ready(1, 1, {'R', 'G', 'B', 'A'});
    app.frame();
    auto result = capture.get();
    REQUIRE(result.ok);
    REQUIRE(result.deferred);
    auto answer = std::async(std::launch::async, [&] { return cb::command_result_to_json(result); });
    started.get_future().wait();
    app.frame();
    CHECK(next.get().ok);
    const auto current = session.publish_frame();
    release.set_value();
    REQUIRE(current);
    REQUIRE(current->page);
    CHECK(current->page->panels.size() == 1);
    const auto image = answer.get().at("result");
    CHECK(image.at("png_base64") == b64("RGBA"));
    CHECK(image.at("width") == 1);
    CHECK(image.at("height") == 1);
    CHECK(image.at("unsettled") == json::array());
    CHECK(encodes == 1);
}

TEST_CASE("app session: a workspace change waits for the earlier capture and seals the event stream") {
    TempDir temp("capture-close");
    AppSession app;
    AppSession::Hooks hooks;
    bool armed = false;
    hooks.request_capture = [&](auto) { armed = true; };
    hooks.run_job = [](const auto&, auto work) { work(); return std::string(); };
    auto opt = options(temp.str("ws"));
    opt.max_per_frame = 1;  // Separate the capture and the close into distinct turns.
    app.start(std::move(opt), std::move(hooks));
    app.ensure_open();
    app.frame();
    REQUIRE(app.session());
    auto& session = *app.session();
    auto capture = session.queue().submit(inv("capture.frame"));
    app.begin_close({cb::EndReason::normal, "The person changed the workspace."});
    app.frame();
    REQUIRE(armed);
    CHECK_FALSE(app.closed());
    app.capture_failed("The renderer stopped.");
    app.frame();
    const auto refusal = capture.get();
    CHECK_FALSE(refusal.ok);
    CHECK_FALSE(refusal.deferred);
    CHECK(refusal.error.message == "The renderer stopped.");
    app.frame();
    REQUIRE(app.closed());
    const auto end = session.events().read(0, {{cb::EventKind::session}}, 1);
    REQUIRE(end.events.size() == 1);
    CHECK(end.events.front().fields.at("end") == "normal");
    CHECK(end.events.front().fields.at("reason") == "The person changed the workspace.");
    session.events().publish_frame(cb::AppEvent{});
    CHECK(session.events().latest() == end.events.front().seq);
}

TEST_CASE("app session: the session ends after the job worker returns") {
    TempDir temp("host-close");
    AppSession app;
    AppSession::Hooks hooks;
    bool requested = false, open = true;
    cb::CommandQueue* queue = nullptr;
    hooks.run_job = [](const auto&, auto work) { work(); return std::string(); };
    hooks.stop_workers = [&] {
        CHECK(queue->is_closing());
        requested = true;
    };
    hooks.workers_pending = [&] { return open; };
    app.start(options(temp.str("ws")), std::move(hooks));
    app.ensure_open();
    app.frame();
    REQUIRE(app.session());
    auto& events = app.session()->events();
    queue = &app.session()->queue();
    app.begin_close({cb::EndReason::shutdown, "Caliper App closed."});
    CHECK_FALSE(requested);
    app.frame();
    CHECK(requested);
    CHECK_FALSE(app.closed());
    CHECK(events.read(0, {{cb::EventKind::session}}, 1).events.empty());
    open = false;
    app.frame();
    CHECK(app.closed());
    CHECK(events.read(0, {{cb::EventKind::session}}, 1).events.size() == 1);
}

TEST_CASE("app session: a job of an instrument process ends before the session") {
    HostWorkspace workspace("remote-job-end");
    auto job = HostWorkspace::running_job();
    const auto id = workspace.jobs.add_remote_view(job);
    REQUIRE(id);
    const auto started = workspace.events.ring->latest();
    std::string state;
    workspace.app.begin_close({cb::EndReason::shutdown, "Caliper App closed."});
    workspace.app.frame();
    // The app requested the end of the job. The instrument process has not sent its last status.
    CHECK_FALSE(workspace.app.closed());
    CHECK_FALSE(workspace.session_ended());
    SUBCASE("the last status arrives") {
        CHECK(workspace.jobs.update_remote_view(id, job));
        job.running = false;
        job.cancelled = true;
        workspace.jobs.update_remote_view(id, job);
        state = "cancelled";
    }
    SUBCASE("the process ends without a last status") {
        workspace.jobs.disconnect_remote_view(id);
        state = "failed";
    }
    workspace.app.frame();
    REQUIRE(workspace.app.closed());
    const auto answer = workspace.follow(id, started);
    REQUIRE_MESSAGE(answer.ok, answer.error.code, ": ", answer.error.message);
    REQUIRE(answer.result().at("events").size() == 1);
    CHECK(answer.result().at("events").front().at("state") == state);
    const auto all = workspace.events.ring->read(0, {}, 1000);
    CHECK(all.events.back().kind == cb::EventKind::session);
}

TEST_CASE("app session: a job that an instrument process reports during the close gets the request to end") {
    HostWorkspace workspace("remote-job-late");
    auto job = HostWorkspace::running_job();
    workspace.local_worker = true;
    workspace.app.begin_close({cb::EndReason::shutdown, "Caliper App closed."});
    workspace.app.frame();
    REQUIRE_FALSE(workspace.app.closed());
    const auto id = workspace.jobs.add_remote_view(job);
    REQUIRE(id);
    CHECK(workspace.jobs.update_remote_view(id, job));
    workspace.local_worker = false;
    workspace.app.frame();
    CHECK_FALSE(workspace.app.closed());
}

TEST_CASE("app session: a workspace change keeps a job of the old workspace out of the next one") {
    HostWorkspace workspace("remote-job-switch");
    workspace.app.begin_close({cb::EndReason::normal, "The person changed the workspace."});
    workspace.app.frame();
    REQUIRE(workspace.app.closed());
    // The steps of switch_workspace() before it closes the instruments. The first status of the job arrives now.
    workspace.app.close();
    workspace.jobs.cancel_all_and_join();
    workspace.events.start();
    auto job = HostWorkspace::running_job();
    const auto id = workspace.jobs.add_remote_view(job);
    CHECK(workspace.events.ring->read(0, {{cb::EventKind::job}}, 1000).events.empty());
    CHECK(workspace.events.jobs().empty());
    workspace.jobs.disconnect_remote_view(id);
    CHECK(workspace.events.jobs().empty());
}

TEST_CASE("app session: Stop reaches an instrument process during the close") {
    HostWorkspace workspace("stop-at-close");
    workspace.local_worker = true;
    workspace.app.begin_close({cb::EndReason::shutdown, "Caliper App closed."});
    workspace.app.frame();
    REQUIRE_FALSE(workspace.app.closed());
    workspace.app.request_instrument_stop("ai.caliperapp.hello-world");
    workspace.app.frame();
    CHECK(workspace.stopped == std::vector<std::string>{"ai.caliperapp.hello-world"});
    workspace.local_worker = false;
    workspace.app.frame();
    REQUIRE(workspace.app.closed());
    // The app draws frames after the session end while an instrument process runs its cleanup.
    workspace.stopped.clear();
    workspace.app.request_instrument_stop("ai.caliperapp.hello-world");
    workspace.app.frame();
    CHECK(workspace.stopped == std::vector<std::string>{"ai.caliperapp.hello-world"});
}

TEST_CASE("app session: quit during a workspace open closes the session on adoption") {
    TempDir temp("quit-open");
    AppSession app;
    AppSession::Hooks hooks;
    std::function<void()> open;
    hooks.run_job = [&](const auto&, auto work) { open = std::move(work); return std::string(); };
    app.start(options(temp.str("ws")), std::move(hooks));
    app.ensure_open();
    app.begin_close({cb::EndReason::shutdown, "Caliper App closed."});
    CHECK_FALSE(app.closed());
    open();
    CHECK_FALSE(app.closed());
    app.frame();
    REQUIRE(app.closed());
    REQUIRE(app.session());
    const auto end = app.session()->queue().end();
    REQUIRE(end);
    CHECK(end->reason == cb::EndReason::shutdown);
}

TEST_CASE("app session: a browser cannot end the workspace through the UI origin") {
    TempDir temp("browser-close");
    auto opened = cb::Session::open(caliper_ui::luau_checks(), temp.str("ws"));
    REQUIRE(opened.session);
    auto close = inv("session.close");
    close.connection = "browser";
    CHECK(opened.session->invoke(std::move(close)).error.code == "command.not_allowed");
    CHECK_FALSE(opened.session->queue().end());
}

TEST_CASE("app session: shutdown answers waiting commands and closes the journal and the database") {
    TempDir t("shutdown");
    const std::string ws = t.str("ws");
    auto opened = cb::Session::open(caliper_ui::luau_checks(), ws);
    REQUIRE(opened.session);
    auto& session = *opened.session;
    REQUIRE(session.invoke(inv("blueprint.new", {{"title", "Kept"}})).ok);
    auto read_back = session.queue().submit(inv("blueprint.get"));
    auto edit = session.queue().submit(inv("panel.create", {{"id", "late"}, {"primitive", "text"},
                                                           {"options", {{"text", "t"}}}}));
    auto undo = session.queue().submit(inv("history.undo"));
    session.close();
    CHECK(read_back.get().error.code == "command.shutdown");
    CHECK(edit.get().error.code == "command.shutdown");
    CHECK(undo.get().error.code == "command.shutdown");
    opened.session.reset();

    // The journal holds what ran, and the database is closed: the workspace
    // opens again in this process.
    const auto read = cb::read_journal(ws + "/journal/commands.jsonl");
    REQUIRE(read.error.ok());
    std::vector<std::string> names;
    for (const auto& e : read.events) names.push_back(e.name);
    CHECK(names == std::vector<std::string>{"blueprint.new"});
    auto again = cb::Session::open(caliper_ui::luau_checks(), ws);
    REQUIRE_MESSAGE(again.session != nullptr, again.error.message);
    const cb::BlueprintReplay replay = cb::replay_blueprint_journal(caliper_ui::luau_checks(), ws);
    REQUIRE(replay.blueprint.has_value());
    CHECK(replay.blueprint->instrument.title == std::optional<std::string>("Kept"));
}

TEST_CASE("app session: where the app cannot read its frame back, capture.frame says why at once") {
    TempDir t("nocapture");
    FrameLoop loop;
    AppSession::Hooks h;
    h.capture_unavailable = "the gl renderer cannot read the window's frame back";
    loop.run(options(t.str("ws")), h);
    cb::Session& s = loop.open();
    const cb::CommandResult r = call(s, inv("capture.frame"));
    CHECK(r.error.code == "capture.unavailable");
    CHECK(r.error.message == "the gl renderer cannot read the window's frame back");
    CHECK(loop.capture_requests == 0);
}

TEST_CASE("app session: the default workspace opens only on demand, a chosen one after the first frame") {
    TempDir t("lazy");
    {
        FrameLoop loop;
        loop.run(options(t.str("default-ws"), false));
        // A frame that ran with no call shows that nothing opens by itself.
        const uint64_t f0 = loop.frames.load();
        // The current frame may already have started. Require a full frame after the observation.
        loop.wait_until([&] { return loop.frames >= f0 + 2; });
        // An open sets its state at once, so these checks also see an open that its worker has yet to run.
        CHECK_FALSE(loop.session.opening());
        CHECK(loop.session.open_error().empty());
        CHECK_FALSE(fs::exists(t.str("default-ws")));   // nothing is created until something needs it
        CHECK(loop.session.session() == nullptr);
        loop.open();
        CHECK(fs::exists(t.str("default-ws") + "/journal/commands.jsonl"));
    }
    // A chosen workspace: nothing before the first frame has been drawn, then
    // opened on a worker and adopted by a later frame. This thread is the
    // frame thread here.
    std::ostringstream err;
    auto session = std::make_unique<AppSession>();
    AppSession::Hooks h;
    h.err = &err;
    session->start(options(t.str("chosen")), h);
    session->frame();
    CHECK(session->session() == nullptr);
    CHECK_FALSE(fs::exists(t.str("chosen")));
    auto adopt = [&] {
        while (!session->session()) {
            REQUIRE_MESSAGE(session->open_error().empty(), session->open_error());
            session->frame();
        }
    };
    adopt();
    REQUIRE(session->session() != nullptr);
    CHECK(session->wait_open(0ms) == session->session());   // never waits on the frame thread
    REQUIRE(session->session()->invoke(inv("blueprint.new", {{"title", "Before switch"}})).ok);
    session = std::make_unique<AppSession>(std::move(session));
    session->start(options(t.str("chosen")), h);
    session->ensure_open();
    adopt();
    REQUIRE(session->session() != nullptr);
    const auto restored = session->session()->open_blueprint();
    REQUIRE(restored);
    CHECK(restored->blueprint.instrument.title == "Before switch");
    session->close();
    CHECK(err.str().find("[session] workspace " + t.str("chosen") + " (--workspace) opened in ") != std::string::npos);
}

TEST_CASE("app session: a workspace that cannot be opened leaves the app running without the builder") {
    TempDir t("bad");
    write_text(t.str("file"), "not a folder");
    FrameLoop loop;
    loop.run(options(t.str("file")));
    CHECK(loop.open_wait() == nullptr);
    CHECK_FALSE(loop.session.open_error().empty());
    loop.wait_until([&] { return !loop.lines().empty(); });
    const uint64_t frames = loop.frames;
    loop.wait_until([&] { return loop.frames > frames; });
    CHECK(loop.frames > frames);   // the frames go on
    loop.finish();
    const auto lines = loop.lines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0][0] == "workspace not opened");
    CHECK(lines[0][1] == activity_path(t.str("file")));
    CHECK(lines[0][2] == loop.session.open_error());
    CHECK(loop.err.str().find("[session] workspace not opened: " + t.str("file") + ": ") != std::string::npos);
}

TEST_CASE("app session: an action after a refused open tries the open again, and a frame does not") {
    TempDir t("open-again");
    bool host_jobs = true;
    SUBCASE("A Host Job Opens the Workspace") {}
    SUBCASE("A Thread of the Session Opens the Workspace") { host_jobs = false; }
    auto other = cb::Session::open(caliper_ui::luau_checks(), t.str("ws"));
    REQUIRE_MESSAGE(other.session, other.error.message);
    write_text(t.str("script.jsonl"), "{\"name\": \"blueprint.new\", \"args\": {\"title\": \"From the Script\"}}\n");

    // The frame thread owns the session, thus the test plays the frame loop itself.
    caliper_host::JobSystem jobs;
    std::ostringstream err;
    std::vector<std::string> refusals;
    std::vector<std::string> detached;
    std::vector<std::string> stopped;
    AppSession app;
    AppSession::Hooks hooks;
    hooks.err = &err;
    hooks.log = [&](const std::string& event, const std::string&, const std::string& detail) {
        if (event == "workspace not opened") refusals.push_back(detail);
    };
    hooks.detach = [&](const std::string& attachment) {
        detached.push_back(attachment);
        return true;
    };
    hooks.stop_instrument = [&](const std::string& id) {
        stopped.push_back(id);
        return true;
    };
    if (host_jobs)
        hooks.run_job = [&jobs](const std::string& label, std::function<void()> fn) {
            return jobs.submit(label, std::move(fn)).refusal;
        };
    AppSession::Options o = options(t.str("ws"));
    o.script = t.str("script.jsonl");
    o.results = t.str("results.jsonl");
    app.start(o, hooks);
    // Runs frames until no open is in progress and a frame has taken its result.
    const auto settle = [&app] {
        while (app.opening()) app.frame();
        app.frame();
    };
    const auto gateway = app.command_gateway();
    const auto command = [&](const std::string& id) {
        caliper_api::CommandRequest r;
        r.id = id;
        r.name = "blueprint.new";
        r.args = R"({"title": "Demo"})";
        r.origin = "api";
        auto pending = gateway->submit(r);
        while (!pending->ready()) app.frame();
        return json::parse(pending->envelope());
    };

    app.frame();
    app.frame();
    settle();
    REQUIRE(refusals.size() == 1);
    CHECK(refusals[0].find("Another session") != std::string::npos);
    const std::string script_result = read_text(t.str("results.jsonl"));
    CHECK_FALSE(script_result.empty());
    CHECK_FALSE(app.script_running());

    // Each action makes one new try, and its answer is the result of that try.
    const json refused = command("api-1");
    settle();
    CHECK(refused["error"]["code"] == "command.not_available");
    CHECK(refusals.size() == 2);
    // The frames between two actions make none.
    for (int i = 0; i < 4; ++i) {
        app.frame();
        CHECK_FALSE(app.opening());
    }
    CHECK(refusals.size() == 2);

    // Detach and Stop need no workspace, thus they also act when the new try is refused.
    app.request_detach("first");
    app.request_instrument_stop("hung");
    settle();
    CHECK(refusals.size() == 3);
    CHECK(detached == std::vector<std::string>{"first"});
    CHECK(stopped == std::vector<std::string>{"hung"});

    other.session.reset();
    for (int i = 0; i < 4; ++i) {
        app.frame();
        CHECK_FALSE(app.opening());
    }
    CHECK(app.session() == nullptr);
    const json opened = command("api-2");
    CHECK_MESSAGE(opened["ok"] == true, opened.dump());
    CHECK(app.session() != nullptr);
    CHECK(app.open_error().empty());
    settle();
    CHECK(refusals.size() <= 3);
    // A request that ended with the refusal does not run again in the open workspace.
    CHECK(detached.size() == 1);
    CHECK(stopped.size() == 1);
    // The script already gave its result. The close joins its thread.
    app.close();
    CHECK(read_text(t.str("results.jsonl")) == script_result);
}

TEST_CASE("app session: Caliper API's gateway opens the default workspace on the first command") {
    TempDir t("gateway");
    FrameLoop loop;
    loop.run(options(t.str("default-ws"), false));
    const auto gateway = loop.session.command_gateway();
    REQUIRE(gateway);
    const auto table = json::parse(gateway->table_json()).at("commands");
    CHECK_FALSE(table.empty());
    // One frame may be in progress. The next one must start and end after the table call.
    const uint64_t f0 = loop.frames.load();
    loop.wait_until([&] { return loop.frames >= f0 + 2; });
    CHECK_FALSE(loop.session.opening());
    CHECK_FALSE(fs::exists(t.str("default-ws")));   // the table needs no workspace

    caliper_api::CommandRequest r;
    r.id = "api-1";
    r.name = "blueprint.new";
    r.args = R"({"title": "Demo"})";
    r.origin = "api";
    std::unique_ptr<caliper_api::PendingCommand> p = gateway->submit(r);
    loop.wait_until([&] { return p->ready(); });
    const json env = json::parse(p->envelope());
    CHECK(env["id"] == "api-1");
    CHECK(env["ok"] == true);
    CHECK(fs::exists(t.str("default-ws") + "/journal/commands.jsonl"));
    CHECK(json::parse(gateway->approval_json("ap-9")) ==
          json{{"approval", "ap-9"}, {"state", "unknown"}});

    // A refused request answers at once; after the session closes, commands
    // answer command.shutdown. The server never sends the origin builder (the
    // browser session's token sends ui, so ui is no longer refused).
    r.origin = "builder";
    std::unique_ptr<caliper_api::PendingCommand> bad = gateway->submit(r);
    REQUIRE(bad->ready());
    CHECK(json::parse(bad->envelope())["error"]["code"] == "command.invalid_invocation");
    loop.finish();
    r.origin = "api";
    std::unique_ptr<caliper_api::PendingCommand> late = gateway->submit(r);
    REQUIRE(late->ready());
    CHECK(json::parse(late->envelope())["error"]["code"] == "command.shutdown");
}
