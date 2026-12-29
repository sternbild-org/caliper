// Demo file preparation uses the host job system while the frame keeps its caller thread.
#include "app/application/workspace_change.h"
#include "app/builder/demo_open.h"
#include "core/commands/queue.h"
#include "core/jobs/job_system.h"
#include "core/session/events.h"
#include "core/session/session.h"
#include "runtime/interface_engine/luau_checks.h"
#include "support/platform/test_proc_posix.h"
#include "support/test_temp.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>

namespace cb = caliper_builder;
namespace fs = std::filesystem;

namespace {

struct DemoPreparationFixture {
    fs::path root = caliper_test::unique_temp_path("demo-preparation");
    caliper_host::BuiltInDemo demo;

    DemoPreparationFixture() {
        demo.id = "waiting";
        demo.title = "Waiting Demo";
        demo.source_dir = (root / "bundle").string();
        demo.run_script = "run.py";
        write("demo.toml", "caliper_demo = 1\nid = \"waiting\"\ntitle = \"Waiting Demo\"\n");
        write("run.py", "print('complete demo')\n");
        write("instruments/view/notes.txt", "complete instrument files\n");
        fs::create_directories(workspace());
    }

    ~DemoPreparationFixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }

    fs::path demos_root() const { return root / "demos"; }
    fs::path workspace() const { return demos_root() / demo.id / "workspace"; }

    void write(const fs::path& relative, const std::string& text) const {
        const auto path = fs::path(demo.source_dir) / relative;
        fs::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary);
        REQUIRE(output.good());
        output << text;
        output.close();
        REQUIRE(output.good());
    }

    std::string read(const fs::path& relative) const {
        std::ifstream input(workspace() / relative, std::ios::binary);
        REQUIRE(input.good());
        std::ostringstream text;
        text << input.rdbuf();
        return text.str();
    }
};

void hold_demo_lock(Proc& holder, const fs::path& workspace) {
    REQUIRE(holder.start("/usr/bin/python3", {"-c",
        "import fcntl, os, signal, sys\n"
        "lock = open(sys.argv[1], 'a')\n"
        "fcntl.flock(lock, fcntl.LOCK_EX)\n"
        "os.kill(os.getpid(), signal.SIGSTOP)\n",
        (workspace / ".caliper-files.lock").string()}, {}));
    // SIGSTOP follows acquisition, and Proc releases the holder at the end of the case.
    REQUIRE(wait_for_child_stop(holder.pid));
}

void release_demo_lock(Proc& holder) {
    REQUIRE(holder.stop(SIGCONT));
    holder.wait();
}

cb::Event wait_demo_job(const std::shared_ptr<cb::EventRing>& events, std::uint64_t id, bool terminal) {
    const cb::EventFilter filter{{cb::EventKind::job}, {}, id};
    for (;;) {
        auto view = events->snapshot(filter);
        REQUIRE_FALSE(view.events.empty());
        auto event = view.events.back();
        const std::string state = event.fields.at("state");
        const bool ended = state == "done" || state == "failed" || state == "cancelled";
        if (terminal ? ended : state != "accepted") return event;
        REQUIRE(events->wait(view.cursor, filter));
    }
}

void cancelled_demo_preparation(bool shutdown) {
    DemoPreparationFixture fixture;
    Proc holder;
    hold_demo_lock(holder, fixture.workspace());
    auto events = std::make_shared<cb::EventRing>();
    caliper_host::JobSystem jobs;
    jobs.set_events(events);
    caliper_host::DemoPreparation pending;
    const auto started = pending.start(jobs, fixture.demo, fixture.demos_root().string());
    REQUIRE_MESSAGE(started.refusal.empty(), started.refusal);
    REQUIRE(started.id != 0);
    const auto active = wait_demo_job(events, started.id, false);
    REQUIRE(active.fields.at("state") == "started");

    // This frame returns while another process still owns the workspace lock.
    CHECK_FALSE(pending.take(jobs).has_value());
    CHECK(pending.opening());
    CHECK_FALSE(holder.exited());
    if (shutdown) jobs.cancel_all();
    else jobs.request_cancel(started.id);
    const auto ended = wait_demo_job(events, started.id, true);
    CHECK(ended.fields.at("state") == "cancelled");
    CHECK(ended.fields.at("end") == (shutdown ? "shutdown" : "cancelled"));
    CHECK_FALSE(holder.exited());
    CHECK(pending.opening());

    const auto prepared = pending.take(jobs);
    REQUIRE(prepared.has_value());
    CHECK(prepared->cancelled);
    CHECK_FALSE(pending.opening());
    CHECK_FALSE(pending.take(jobs).has_value());
    CHECK_FALSE(jobs.workers_pending());
    CHECK_FALSE(fs::exists(fixture.workspace() / "demo.toml"));
    CHECK_FALSE(fs::exists(fixture.workspace() / "run.py"));
    CHECK_FALSE(fs::exists(fixture.workspace() / "instruments/view/notes.txt"));
}

}  // namespace

TEST_CASE("demo preparation: the frame continues and a second start shares the pending job") {
    DemoPreparationFixture fixture;
    Proc holder;
    hold_demo_lock(holder, fixture.workspace());
    auto events = std::make_shared<cb::EventRing>();
    caliper_host::JobSystem jobs;
    jobs.set_events(events);
    caliper_host::DemoPreparation pending;
    const auto first = pending.start(jobs, fixture.demo, fixture.demos_root().string(), "overview");
    REQUIRE_MESSAGE(first.refusal.empty(), first.refusal);
    REQUIRE(first.id != 0);
    const auto active = wait_demo_job(events, first.id, false);
    REQUIRE(active.fields.at("state") == "started");

    // The frame can inspect the pending job before the holder releases the lock.
    CHECK_FALSE(pending.take(jobs).has_value());
    CHECK(pending.opening());
    CHECK_FALSE(holder.exited());
    const auto second = pending.start(jobs, fixture.demo, fixture.demos_root().string(), "view", "loss", true);
    CHECK(second.refusal.empty());
    CHECK(second.id == first.id);
    CHECK(events->job_snapshot()->size() == 1);
    CHECK_FALSE(fs::exists(fixture.workspace() / "demo.toml"));

    release_demo_lock(holder);
    const auto ended = wait_demo_job(events, first.id, true);
    CHECK(ended.fields.at("state") == "done");
    CHECK(ended.fields.at("end") == "normal");
    CHECK(pending.opening());
    const auto prepared = pending.take(jobs);
    REQUIRE(prepared.has_value());
    CHECK_FALSE(prepared->cancelled);
    CHECK(prepared->error.empty());
    CHECK(prepared->demo.id == fixture.demo.id);
    CHECK(prepared->workspace == fixture.workspace().string());
    CHECK(prepared->instrument == "view");
    CHECK(prepared->stream == "loss");
    CHECK(prepared->mnist_script);
    CHECK(fixture.read("demo.toml") == "caliper_demo = 1\nid = \"waiting\"\ntitle = \"Waiting Demo\"\n");
    CHECK(fixture.read("run.py") == "print('complete demo')\n");
    CHECK(fixture.read("instruments/view/notes.txt") == "complete instrument files\n");
    CHECK(fs::is_regular_file(fixture.workspace() / ".caliper-bundled-files.json"));
    CHECK_FALSE(pending.opening());
    CHECK_FALSE(pending.take(jobs).has_value());
    CHECK_FALSE(jobs.workers_pending());
}

TEST_CASE("demo preparation: the cover stays until the old session releases the workspace") {
    using caliper_app::WorkspaceChange;
    DemoPreparationFixture fixture;
    bool worker_pending = true;
    auto old = cb::Session::open(caliper_ui::luau_checks(), (fixture.root / "old").string());
    REQUIRE_MESSAGE(old.session, old.error.message);
    auto& queue = old.session->queue();

    auto events = std::make_shared<cb::EventRing>();
    caliper_host::JobSystem jobs;
    jobs.set_events(events);
    caliper_host::DemoPreparation pending;
    WorkspaceChange next;
    const auto opening = [&] { return next.opening_demo(pending.opening()); };
    const auto started = pending.start(jobs, fixture.demo, fixture.demos_root().string());
    REQUIRE_MESSAGE(started.refusal.empty(), started.refusal);
    CHECK(opening());
    REQUIRE(wait_demo_job(events, started.id, true).fields.at("state") == "done");
    auto result = pending.take(jobs);
    REQUIRE(result.has_value());
    std::string workspace;
    next = {WorkspaceChange::Target::demo, [&, prepared = std::move(*result)] {
        CHECK(opening());
        workspace = prepared.workspace;
    }};
    queue.close_steps().open = [&] { return worker_pending; };
    cb::CommandInvocation close;
    close.name = "session.close";
    auto reply = queue.submit(std::move(close));
    CHECK(opening());

    // The close starts in this drain. Only the worker reply can finish it.
    queue.drain();
    CHECK(reply.get().ok);
    CHECK(queue.is_closing());
    CHECK(opening());
    queue.post_reply([&] { worker_pending = false; });
    queue.drain();
    REQUIRE(queue.is_shut_down());
    CHECK(workspace.empty());
    CHECK(opening());

    next.apply();
    CHECK(workspace == fixture.workspace().string());
    CHECK_FALSE(opening());
    next = {WorkspaceChange::Target::project, [] {}};
    CHECK_FALSE(opening());
}

TEST_CASE("demo preparation: Cancel ends the job before the lock holder releases it") {
    cancelled_demo_preparation(false);
}

TEST_CASE("demo preparation: quit ends the job before the lock holder releases it") {
    cancelled_demo_preparation(true);
}

TEST_CASE("demo preparation: a failure carries the reason back to the frame") {
    DemoPreparationFixture fixture;
    fixture.demo.source_dir.clear();
    auto events = std::make_shared<cb::EventRing>();
    caliper_host::JobSystem jobs;
    jobs.set_events(events);
    caliper_host::DemoPreparation pending;
    const auto started = pending.start(jobs, fixture.demo, fixture.demos_root().string());
    REQUIRE_MESSAGE(started.refusal.empty(), started.refusal);
    const auto ended = wait_demo_job(events, started.id, true);
    CHECK(ended.fields.at("state") == "failed");
    auto result = pending.take(jobs);
    REQUIRE(result.has_value());
    CHECK(result->error == "demo source directory is empty");
    CHECK(result->workspace.empty());
    CHECK_FALSE(result->cancelled);
}
