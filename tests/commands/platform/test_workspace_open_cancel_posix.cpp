// A workspace job must end after cancellation while another process holds the file lock.
#include "app/builder/app_session.h"
#include "core/jobs/job_system.h"
#include "core/session/events.h"
#include "support/app_fixture.h"
#include "support/platform/test_proc_posix.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>

namespace cb = caliper_builder;
namespace fs = std::filesystem;
using caliper_host::AppSession;
using caliper_test::TempDir;

TEST_CASE("app session: Cancel ends a workspace open while another process holds the file lock") {
    TempDir workspace("cancel-open");
    fs::create_directories(workspace.str("instruments/.staging"));
    caliper_host::JobSystem jobs;
    AppSession app;

    // The child's stop confirms ownership. Its destructor releases the lock after the assertions.
    Proc holder;
    REQUIRE(holder.start("/usr/bin/python3", {"-c",
        "import fcntl, os, signal, sys\n"
        "lock = open(sys.argv[1], 'a')\n"
        "fcntl.flock(lock, fcntl.LOCK_EX)\n"
        "os.kill(os.getpid(), signal.SIGSTOP)\n",
        workspace.str(".caliper-files.lock")}, {}));
    REQUIRE(wait_for_child_stop(holder.pid));

    AppSession::Options options;
    options.workspace = workspace.path.string();
    auto events = std::make_shared<cb::EventRing>();
    options.events = events;
    jobs.set_events(events);
    AppSession::Hooks hooks;
    std::uint64_t id = 0;
    hooks.run_job = [&](const std::string& label, auto work) {
        auto job = jobs.submit(label, std::move(work));
        id = job.id;
        return job.refusal;
    };
    app.start(std::move(options), std::move(hooks));
    app.ensure_open();
    REQUIRE(id != 0);

    const cb::EventFilter filter{{cb::EventKind::job}, {}, id};
    auto initial = events->snapshot(filter);
    REQUIRE_FALSE(initial.events.empty());
    if (initial.events.back().fields.at("state") == "accepted") {
        REQUIRE(events->wait(initial.cursor, filter));
        initial = events->snapshot(filter);
    }
    REQUIRE(initial.events.back().fields.at("state") == "started");
    const auto cursor = initial.cursor;
    jobs.request_cancel(id);
    REQUIRE(events->wait(cursor, filter));
    const auto result = events->snapshot(filter);
    REQUIRE_FALSE(result.events.empty());
    CHECK(result.events.back().fields.at("state") == "cancelled");
    CHECK(result.events.back().fields.at("end") == "cancelled");
    CHECK_FALSE(jobs.is_running(id));
    CHECK_FALSE(holder.exited());
    app.frame();
    CHECK_FALSE(app.opening());
    CHECK_FALSE(app.session());
}
