#include <doctest/doctest.h>
#include "app/builder/app_session.h"
#include "protocol/caliper_codes.gen.h"
#include "core/platform/crash_guard.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "app/api/process_start.h"
#include "app/application/instrument_start.h"
#include "core/jobs/job_system.h"
#include "protocol/net/json.h"
#include "../support/test_temp.h"
#include <caliper/fixture_host.h>
#include <caliper/services/jobs_v1.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <stdexcept>
#include <string>
#include <thread>
#ifdef _WIN32
// POSIX setenv/unsetenv don't exist on MSVC; _putenv_s with "" removes.
#define setenv(k, v, overwrite) _putenv_s(k, v)
#define unsetenv(k) _putenv_s(k, "")
#else
#include "runtime/instrument_process/parent_watch.h"
#include <csignal>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
using namespace caliper_host;

static bool names_a_fault(const std::string& fault) {
    // POSIX guard reports "SIGSEGV (...)" / "SIGBUS (...)", Windows "SEH ...".
    return fault.find("SIG") != std::string::npos ||
           fault.find("SEH") != std::string::npos;
}

#if defined(__SANITIZE_THREAD__)
constexpr bool kThreadSanitizer = true;
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
constexpr bool kThreadSanitizer = true;
#else
constexpr bool kThreadSanitizer = false;
#endif
#else
constexpr bool kThreadSanitizer = false;
#endif

bool skip_deliberate_fault() {
    // TSan's stack and shadow memory change how deliberate memory faults arrive.
    // In particular, the recursion can spin instead of reaching its guard page.
    if constexpr (kThreadSanitizer) {
        MESSAGE("deliberate memory fault skipped under ThreadSanitizer");
        return true;
    }
    return false;
}

#ifndef _WIN32
TEST_CASE("loader: an instrument process can end its watch while its parent lives") {
    const pid_t parent = getppid();
    {
        caliper_surface::ParentWatch watch(parent);
        REQUIRE(watch.running());
    }
    CHECK(getppid() == parent);
}

static bool expected_termination_signal(int status) {
    const int signal = WTERMSIG(status);
    bool expected = signal == SIGSEGV || signal == SIGBUS;
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
    expected = expected || signal == SIGABRT;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(undefined_behavior_sanitizer)
    expected = expected || signal == SIGABRT;
#endif
#endif
    return expected;
}
#endif

TEST_CASE("guard: normal call passes through, side effects run") {
    int x = 0;
    auto r = guarded_call([&] { x = 42; });
    CHECK(r.ok);
    CHECK(r.fault.empty());
    CHECK(r.kind == FaultKind::None);
    CHECK(x == 42);
}

TEST_CASE("guard: null write is contained and named") {
    if (skip_deliberate_fault()) return;
    auto r = guarded_call([] {
        volatile int* p = nullptr;
        *p = 1;
    });
    CHECK_FALSE(r.ok);
    // macOS arm64 reports EXC_BAD_ACCESS as SIGSEGV or SIGBUS — accept either.
    // The Windows guard reports "SEH exception 0x...".
    CHECK(names_a_fault(r.fault));
}

TEST_CASE("guard: handlers restore — ok call after a crash works") {
    if (skip_deliberate_fault()) return;
    (void)guarded_call([] { volatile int* p = nullptr; *p = 1; });
    int x = 0;
    auto r = guarded_call([&] { x = 7; });
    CHECK(r.ok);
    CHECK(x == 7);
}

TEST_CASE("guard: C++ exception is contained and named") {
    auto r = guarded_call([] { throw std::runtime_error("instrument said no"); });
    CHECK_FALSE(r.ok);
    CHECK(r.fault.find("exception") != std::string::npos);
    CHECK(r.fault.find("instrument said no") != std::string::npos);
    CHECK(r.kind == FaultKind::Exception);
    // And the guard is re-armed: a fault right after is still contained.
    auto f = guarded_call([] { volatile int* p = nullptr; *p = 1; });
    CHECK_FALSE(f.ok);
    CHECK(names_a_fault(f.fault));
    CHECK(f.kind == FaultKind::Signal);
}

TEST_CASE("guard: non-std exception is contained") {
    auto r = guarded_call([] { throw 42; });
    CHECK_FALSE(r.ok);
    CHECK(r.fault.find("exception") != std::string::npos);
    CHECK(r.kind == FaultKind::Exception);
}

TEST_CASE("guard: fault_kind_of reads a reason's kind, erring toward signal") {
    // The guard's own texts, bare and as a background job reports them.
    CHECK(fault_kind_of("") == FaultKind::None);
    CHECK(fault_kind_of("C++ exception: boom") == FaultKind::Exception);
    CHECK(fault_kind_of("C++ exception (non-std type)") == FaultKind::Exception);
    CHECK(fault_kind_of("background job \"train\": C++ exception: no data") ==
          FaultKind::Exception);
    CHECK(fault_kind_of("SIGSEGV (invalid memory access)") == FaultKind::Signal);
    CHECK(fault_kind_of("background job \"train\": SIGBUS (bad memory "
                        "alignment/mapping)") == FaultKind::Signal);
    CHECK(fault_kind_of("SEH exception 0xC0000005") == FaultKind::Signal);
    // MSVC's report of a C++ throw it could not unwind is an SEH code: a
    // signal, so no in-process restart.
    CHECK(fault_kind_of("SEH exception 0xE06D7363") == FaultKind::Signal);
    // An instrument chooses its job labels and exception texts. A label that
    // reads like an exception cannot make a signal restartable, and an
    // exception whose text ends like a signal errs the safe way.
    CHECK(fault_kind_of("background job \"C++ exception: x\": SIGSEGV "
                        "(invalid memory access)") == FaultKind::Signal);
    CHECK(fault_kind_of("C++ exception: saw SIGILL (illegal instruction)") ==
          FaultKind::Signal);
    // Anything the guard never wrote is not trusted as an exception.
    CHECK(fault_kind_of("crashed") == FaultKind::Signal);
}

namespace {
// Recursion the optimizer cannot flatten: the depth is runtime, the frame is
// written through volatile, and the call goes through a volatile pointer.
int (*volatile g_recurse)(int) = nullptr;
int recurse(int depth) {
    volatile char frame[1024];
    frame[0] = static_cast<char>(depth);
    frame[sizeof frame - 1] = frame[0];
    return g_recurse(depth + 1) + frame[sizeof frame - 1];
}
} // namespace

TEST_CASE("guard: stack overflow is contained") {
    if (skip_deliberate_fault()) return;
    // The fault lands on the guard page with no stack left for a handler —
    // only the per-thread alternate stack makes this catchable at all.
    g_recurse = &recurse;
    auto r = guarded_call([] { (void)g_recurse(0); });
    CHECK_FALSE(r.ok);
    CHECK(names_a_fault(r.fault));
    CHECK(r.kind == FaultKind::Signal);
    // The guard must still work on this thread afterwards, for an ordinary
    // fault and for a second overflow.
    auto f = guarded_call([] { volatile int* p = nullptr; *p = 1; });
    CHECK_FALSE(f.ok);
    auto again = guarded_call([] { (void)g_recurse(0); });
    CHECK_FALSE(again.ok);
    CHECK(names_a_fault(again.fault));
    int x = 0;
    CHECK(guarded_call([&] { x = 1; }).ok);
    CHECK(x == 1);
}

static bool names_exception(const std::string& text, const char* what) {
    // POSIX reports "C++ exception: <what>". MSVC under /EHsc may not unwind a
    // C++ throw through an extern "C" function pointer, in which case the SEH
    // frame reports it as "SEH exception 0xE06D7363" — still a quarantine.
    return text.find(what) != std::string::npos ||
           text.find("SEH") != std::string::npos;
}

TEST_CASE("guard: exception thrown by an instrument quarantines it, host survives") {
    // Same loader path as the fault-in-frame case in ../../src/runtime/instrument_host/tests/test_loader.cpp, with a
    // C++ throw instead of the null write. The CALIPER_INSTRUMENT sugar (hello)
    // catches at the ABI boundary, as it should, so the fixture is a raw
    // descriptor that doesn't: the exception reaches the loader's
    // guarded_call and the instrument quarantines exactly as it would for a
    // signal, naming the exception.
    caliper::testing::FixtureHost fx;
    CaliperFrameInfo fi{}; fi.struct_size = sizeof fi;
    const HostCaps caps{4, "0.6.0", {"caliper.ui.v1", "caliper.log.v1"}};
    auto find_throwing = [](InstrumentLoader& L) {
        for (int k = 0; k < L.count(); k++)
            if (L.at(k).manifest.id == "ai.caliperapp.test.throwing") return k;
        return -1;
    };

    SUBCASE("thrown from frame()") {
        unsetenv("CALIPER_THROWING_WHERE");            // fixture default
        InstrumentLoader L(caps, CALIPER_TEST_DATA_ROOT);
        L.scan(CALIPER_TEST_FIXTURES_DIR);
        int i = find_throwing(L);
        REQUIRE(i >= 0);
        REQUIRE(L.launch(i, *fx.host()));
        CHECK_FALSE(L.frame(i, fi));                   // throw -> quarantined
        CHECK(L.at(i).status == InstrumentStatus::Quarantined);
        CHECK(L.at(i).status_text.find("frame()") != std::string::npos);
        CHECK(names_exception(L.at(i).status_text, "throwing_instrument.frame"));
        CHECK_FALSE(L.frame(i, fi));                   // never called again
    }
    SUBCASE("thrown from initialize()") {
        setenv("CALIPER_THROWING_WHERE", "initialize", 1);
        InstrumentLoader L(caps, CALIPER_TEST_DATA_ROOT);
        L.scan(CALIPER_TEST_FIXTURES_DIR);
        int i = find_throwing(L);
        REQUIRE(i >= 0);
        CHECK_FALSE(L.launch(i, *fx.host()));
        CHECK(L.at(i).status == InstrumentStatus::Quarantined);
        CHECK(L.at(i).status_text.find("initialize()") != std::string::npos);
        CHECK(names_exception(L.at(i).status_text, "throwing_instrument.initialize"));
        unsetenv("CALIPER_THROWING_WHERE");
    }
    // The host (this test process) is alive to assert all of the above.
}

namespace {
// The fixture submits one job at a time. Its owner publishes the outcome after it records the fault.
struct JobResult : caliper_builder::JobEventSink {
    using State = caliper_builder::JobState;
    struct Record : caliper_builder::JobPublication {
        std::promise<State> result;
        void report(const caliper_builder::JobEvent& event) override {
            if (event.state == State::Done || event.state == State::Failed || event.state == State::Cancelled)
                result.set_value(event.state);
        }
    };
    std::future<State> end;
    std::unique_ptr<caliper_builder::JobPublication> track_job() override {
        auto record = std::make_unique<Record>();
        end = record->result.get_future();
        return record;
    }
};

// caliper.jobs.v1 over a test-owned JobSystem: host_services.cpp's thunks
// minus the process-wide store. C tables carry no user data, hence the static.
JobSystem* g_test_jobs = nullptr;
uint64_t tj_submit(const char* label, CaliperJobFn fn, void* user) {
    return g_test_jobs->submit_guarded(label ? label : "(job)", fn, user);
}
void  tj_cancel(uint64_t id)   { g_test_jobs->request_cancel(id); }
bool  tj_running(uint64_t id)  { return g_test_jobs->is_running(id); }
float tj_progress(uint64_t id) { return g_test_jobs->progress_of(id); }
const CaliperJobsV1 kTestJobs = {sizeof(CaliperJobsV1), &tj_submit, &tj_cancel,
                                 &tj_running, &tj_progress};
} // namespace

TEST_CASE("loader: an initialization refusal keeps the instance until its worker returns") {
    struct Hold {
        std::promise<void> entered, release, returned;
        std::promise<bool> cancelled;
        CaliperJobFn run = nullptr;
    } hold;
    // The service has no context pointer. Keep the callback on this job's
    // thread until the test releases it, outside the instrument instance.
    static Hold* current;
    current = &hold;
    JobSystem jobs;
    g_test_jobs = &jobs;
    CaliperJobsV1 service = kTestJobs;
    service.submit = [](const char* label, CaliperJobFn fn, void* user) {
        current->run = fn;
        auto id = tj_submit(label, [](void* ptr, const CaliperJobControl* control) {
            current->returned.set_value_at_thread_exit();
            current->run(ptr, control);
            current->entered.set_value();
            current->release.get_future().get();
            current->cancelled.set_value(control->cancelled(control));
        }, user);
        current->entered.get_future().get();
        return id;
    };
    caliper::testing::FixtureHost fx;
    fx.provide(CALIPER_JOBS_V1, &service);
    const HostCaps caps{4, "0.6.0", {"caliper.ui.v1", "caliper.log.v1", "caliper.jobs.v1"}};
    InstrumentLoader loader(caps, CALIPER_TEST_DATA_ROOT, &jobs);
    loader.scan(CALIPER_TEST_FIXTURES_DIR);
    const int i = loader.find("ai.caliperapp.test.throwing");
    REQUIRE(i >= 0);
    setenv("CALIPER_THROWING_WHERE", "refused-job", 1);
    CHECK_FALSE(loader.launch(i, *fx.host()));
    unsetenv("CALIPER_THROWING_WHERE");
    CHECK(loader.at(i).status == InstrumentStatus::Failed);
    auto destroyed = [&] {
        int n = 0;
        for (const auto& line : fx.log_lines()) n += line == "throwing.destroy";
        return n;
    };
    SUBCASE("catalog refresh") { loader.close_all(); }
    SUBCASE("failed entry stays in the catalog") { CHECK(loader.at(i).instance == nullptr); }
    loader.poll_processes();
    CHECK(destroyed() == 0);
    hold.release.set_value();
    hold.returned.get_future().get();
    loader.poll_processes();
    CHECK(hold.cancelled.get_future().get());
    CHECK(destroyed() == 1);
    loader.close_all();
    CHECK(destroyed() == 1);
    g_test_jobs = nullptr;
    current = nullptr;
}

TEST_CASE("guard: a fault in an instrument's background job quarantines the instrument") {
    if (skip_deliberate_fault()) return;
    // The fixture submits a jobs.v1 job from its first frame(); the JOB fails
    // and frame() itself returns normally. The loader had its JobOwnerScope up
    // around that frame(), so the fault is pinned on the instrument, which is
    // quarantined before its next call — exactly like a fault in frame().
    JobSystem js;
    auto job = std::make_shared<JobResult>();
    js.set_events(job);
    g_test_jobs = &js;
    caliper::testing::FixtureHost fx;
    fx.provide(CALIPER_JOBS_V1, &kTestJobs);
    CaliperFrameInfo fi{}; fi.struct_size = sizeof fi;
    const HostCaps caps{4, "0.6.0",
                        {"caliper.ui.v1", "caliper.log.v1", "caliper.jobs.v1"}};
    auto launch_and_fail_a_job = [&](InstrumentLoader& L, const char* where) {
        setenv("CALIPER_THROWING_WHERE", where, 1);
        L.scan(CALIPER_TEST_FIXTURES_DIR);
        int i = -1;
        for (int k = 0; k < L.count(); k++)
            if (L.at(k).manifest.id == "ai.caliperapp.test.throwing") i = k;
        REQUIRE(i >= 0);
        REQUIRE(L.launch(i, *fx.host()));
        CHECK(L.frame(i, fi));                       // submits; frame is fine
        REQUIRE(job->end.get() == JobResult::State::Failed);
        CHECK(js.views().front().failed);
        CHECK(L.at(i).status == InstrumentStatus::Active);   // not yet: next call
        return i;
    };

    SUBCASE("memory fault in the job") {
        InstrumentLoader L(caps, CALIPER_TEST_DATA_ROOT);
        const int i = launch_and_fail_a_job(L, "job-fault");
        CHECK_FALSE(L.frame(i, fi));                 // quarantined, not called
        CHECK(L.at(i).status == InstrumentStatus::Quarantined);
        CHECK(L.at(i).status_text.find("crashed in background job") !=
              std::string::npos);
        CHECK(names_a_fault(L.at(i).status_text));
        CHECK(L.at(i).instance == nullptr);          // abandoned, never destroyed
        CHECK_FALSE(L.frame(i, fi));                 // never called again
    }
    SUBCASE("exception thrown by the job") {
        InstrumentLoader L(caps, CALIPER_TEST_DATA_ROOT);
        const int i = launch_and_fail_a_job(L, "job");
        CHECK_FALSE(L.frame(i, fi));
        CHECK(L.at(i).status == InstrumentStatus::Quarantined);
        CHECK(names_exception(L.at(i).status_text, "throwing_instrument.job"));
    }
    SUBCASE("going home after the job faulted abandons, not cleans up") {
        InstrumentLoader L(caps, CALIPER_TEST_DATA_ROOT);
        const int i = launch_and_fail_a_job(L, "job-fault");
        L.teardown(i);                               // the Home path
        CHECK(L.at(i).status == InstrumentStatus::Quarantined);
        CHECK(L.at(i).instance == nullptr);
    }
    unsetenv("CALIPER_THROWING_WHERE");
    // The host (this test process) is alive, and the job system still works.
    std::atomic<bool> ran{false};
    uint64_t id = js.submit("after", [](void* u, const CaliperJobControl*) {
        static_cast<std::atomic<bool>*>(u)->store(true);
    }, &ran);
    CHECK(job->end.get() == JobResult::State::Done);
    CHECK_FALSE(js.is_running(id));
    CHECK(ran.load());
    g_test_jobs = nullptr;
}

TEST_CASE("app: a job of an instrument that throws in initialize() ends before the release") {
    JobSystem js;
    g_test_jobs = &js;
    caliper::testing::FixtureHost fx;
    fx.provide(CALIPER_JOBS_V1, &kTestJobs);
    auto job_runs = [&] {
        for (const auto& view : js.views())
            if (view.running) return true;
        return false;
    };
    auto releases = [&] {
        int n = 0;
        for (const auto& line : fx.log_lines()) n += line == "throwing.destroy";
        return n;
    };
    int joins = 0;
    auto join = [&] {
        ++joins;
        CHECK(job_runs());   // it ends only by the cancellation
        js.cancel_all_and_join();
    };
    InstrumentLoader L({4, "0.6.0", {"caliper.ui.v1", "caliper.log.v1", "caliper.jobs.v1"}},
                       CALIPER_TEST_DATA_ROOT);
    L.scan(CALIPER_TEST_FIXTURES_DIR);
    const int i = L.find("ai.caliperapp.test.throwing");
    REQUIRE(i >= 0);
    const auto launch = [&] { return L.launch(i, *fx.host()); };
    const auto restart = [&] { return L.restart(i, *fx.host()); };

    SUBCASE("after a launch and after each restart") {
        setenv("CALIPER_THROWING_WHERE", "initialize-job", 1);
        CHECK_FALSE(start_instrument(L, i, launch, join));
        CHECK(L.at(i).stale_instance != nullptr);
        CHECK_FALSE(job_runs());
        CHECK(joins == 1);
        CHECK(releases() == 0);
        CHECK_FALSE(start_instrument(L, i, restart, join));
        CHECK_FALSE(job_runs());
        CHECK(joins == 2);
        CHECK(releases() == 1);
        L.close_all();
        CHECK(releases() == 2);
    }
    SUBCASE("a start that keeps no instance joins nothing") {
        setenv("CALIPER_THROWING_WHERE", "refused-destroy", 1);
        CHECK_FALSE(start_instrument(L, i, launch, join));
        CHECK(joins == 0);
    }
    SUBCASE("a start that succeeds joins nothing") {
        setenv("CALIPER_THROWING_WHERE", "none", 1);
        CHECK(start_instrument(L, i, launch, join));
        CHECK(joins == 0);
    }
    unsetenv("CALIPER_THROWING_WHERE");
    L.close_all();
    g_test_jobs = nullptr;
}

TEST_CASE("loader: an exception in initialize() keeps the instance until its worker returns") {
    struct Hold {
        std::promise<void> release, returned;
        CaliperJobFn run = nullptr;
    } hold;
    // As above: the service has no context pointer.
    static Hold* current;
    current = &hold;
    JobSystem jobs;
    g_test_jobs = &jobs;
    CaliperJobsV1 service = kTestJobs;
    service.submit = [](const char* label, CaliperJobFn fn, void* user) {
        current->run = fn;
        return tj_submit(label, [](void* ptr, const CaliperJobControl* control) {
            current->returned.set_value_at_thread_exit();
            current->run(ptr, control);   // returns at the cancellation
            current->release.get_future().get();
        }, user);
    };
    caliper::testing::FixtureHost fx;
    fx.provide(CALIPER_JOBS_V1, &service);
    InstrumentLoader loader({4, "0.6.0", {"caliper.ui.v1", "caliper.log.v1", "caliper.jobs.v1"}},
                            CALIPER_TEST_DATA_ROOT, &jobs);
    loader.scan(CALIPER_TEST_FIXTURES_DIR);
    const int i = loader.find("ai.caliperapp.test.throwing");
    REQUIRE(i >= 0);
    auto destroyed = [&] {
        int n = 0;
        for (const auto& line : fx.log_lines()) n += line == "throwing.destroy";
        return n;
    };
    auto finish_job = [&] {
        hold.release.set_value();
        // Only the thread exit matters. get() also reads the result that
        // libstdc++ publishes outside TSan's view in its exit handler.
        hold.returned.get_future().wait();
    };
    setenv("CALIPER_THROWING_WHERE", "initialize-job", 1);
    CHECK_FALSE(start_instrument(loader, i, [&] { return loader.launch(i, *fx.host()); },
                                 [&] { CHECK_FALSE(jobs.close_owner(loader.at(i).jobs)); }));
    setenv("CALIPER_THROWING_WHERE", "none", 1);
    REQUIRE(loader.at(i).stale_instance != nullptr);
    SUBCASE("restart") {
        CHECK_FALSE(loader.restart(i, *fx.host()));
        CHECK(loader.at(i).status_text == "A job of the previous instance still runs.");
        CHECK(loader.restartable(i));
        CHECK(destroyed() == 0);
        finish_job();
        CHECK(loader.restart(i, *fx.host()));
        CHECK(destroyed() == 1);
    }
    SUBCASE("catalog refresh") {
        loader.close_all();
        loader.poll_processes();
        CHECK(destroyed() == 0);
        finish_job();
        loader.poll_processes();
        CHECK(destroyed() == 1);
    }
    unsetenv("CALIPER_THROWING_WHERE");
    loader.close_all();
    g_test_jobs = nullptr;
}

TEST_CASE("loader: restart is offered after a C++ exception, refused after a signal") {
    if (skip_deliberate_fault()) return;
    // A quarantine by exception keeps the instance (the stack unwound, its
    // destructors ran) and restart() unloads it and launches a fresh one; a
    // quarantine by signal abandons it and restart() refuses, since memory
    // the old instance may have corrupted is still this process's.
    JobSystem js;
    auto job = std::make_shared<JobResult>();
    js.set_events(job);
    g_test_jobs = &js;
    caliper::testing::FixtureHost fx;
    fx.provide(CALIPER_JOBS_V1, &kTestJobs);
    CaliperFrameInfo fi{}; fi.struct_size = sizeof fi;
    const HostCaps caps{4, "0.6.0",
                        {"caliper.ui.v1", "caliper.log.v1", "caliper.jobs.v1"}};
    auto count = [&](const char* line) {
        int n = 0;
        for (const auto& l : fx.log_lines()) n += l == line;
        return n;
    };
    auto launch_in = [&](InstrumentLoader& L, const char* where) {
        setenv("CALIPER_THROWING_WHERE", where, 1);
        L.scan(CALIPER_TEST_FIXTURES_DIR);
        int i = -1;
        for (int k = 0; k < L.count(); k++)
            if (L.at(k).manifest.id == "ai.caliperapp.test.throwing") i = k;
        REQUIRE(i >= 0);
        return i;
    };
    // The fresh instance must not fail again: the fixture fails nowhere now.
    auto restart_ok = [&](InstrumentLoader& L, int i) {
        setenv("CALIPER_THROWING_WHERE", "none", 1);
        REQUIRE(L.restart(i, *fx.host()));
        CHECK(L.at(i).status == InstrumentStatus::Active);
        CHECK(L.at(i).fault_kind == FaultKind::None);
        CHECK(L.at(i).stale_instance == nullptr);
        CHECK(L.at(i).status_text.empty());
        CHECK(L.frame(i, fi));                       // the new instance runs
        CHECK(L.frame(i, fi));
    };
    auto refused = [&](InstrumentLoader& L, int i) {
        const std::string why = L.at(i).status_text;
        setenv("CALIPER_THROWING_WHERE", "none", 1);
        const int inits = count("throwing.initialize");
        CHECK_FALSE(L.restartable(i));
        CHECK_FALSE(L.restart(i, *fx.host()));
        CHECK(L.at(i).status == InstrumentStatus::Quarantined);
        CHECK(L.at(i).status_text == why);           // unchanged
        CHECK(L.at(i).stale_instance == nullptr);    // abandoned
        CHECK(count("throwing.initialize") == inits);   // nothing launched
        CHECK_FALSE(L.frame(i, fi));
    };

    SUBCASE("exception in frame(): cleanup and destroy, then a fresh instance") {
        InstrumentLoader L(caps, CALIPER_TEST_DATA_ROOT);
        const int i = launch_in(L, "frame");
        REQUIRE(L.launch(i, *fx.host()));
        CHECK_FALSE(L.frame(i, fi));
        CHECK(L.at(i).fault_kind == FaultKind::Exception);
        CHECK(L.at(i).instance == nullptr);          // never called again...
        CHECK(L.at(i).stale_instance != nullptr);    // ...but kept to release
        CHECK(L.restartable(i));
        L.teardown(i);                               // the Home path: no-op
        CHECK(L.at(i).status == InstrumentStatus::Quarantined);
        CHECK(count("throwing.cleanup") == 0);
        restart_ok(L, i);
        CHECK(count("throwing.cleanup") == 1);
        CHECK(count("throwing.destroy") == 1);
        CHECK(count("throwing.initialize") == 2);
    }
    SUBCASE("exception in initialize(): destroy only, then a fresh instance") {
        InstrumentLoader L(caps, CALIPER_TEST_DATA_ROOT);
        const int i = launch_in(L, "initialize");
        CHECK_FALSE(L.launch(i, *fx.host()));
        CHECK(L.at(i).status == InstrumentStatus::Quarantined);
        CHECK(L.at(i).fault_kind == FaultKind::Exception);
        CHECK(L.restartable(i));
        restart_ok(L, i);
        CHECK(count("throwing.cleanup") == 0);       // it never initialized
        CHECK(count("throwing.destroy") == 1);
    }
    SUBCASE("exception thrown by a background job") {
        InstrumentLoader L(caps, CALIPER_TEST_DATA_ROOT);
        const int i = launch_in(L, "job");
        REQUIRE(L.launch(i, *fx.host()));
        CHECK(L.frame(i, fi));                       // submits the job
        REQUIRE(job->end.get() == JobResult::State::Failed);
        CHECK_FALSE(L.frame(i, fi));                 // quarantined here
        CHECK(L.at(i).fault_kind == FaultKind::Exception);
        CHECK(L.restartable(i));
        js.cancel_all_and_join();                    // the Home path
        restart_ok(L, i);
        CHECK(count("throwing.cleanup") == 1);
        CHECK(count("throwing.destroy") == 1);
    }
    SUBCASE("memory fault in frame(): refused") {
        InstrumentLoader L(caps, CALIPER_TEST_DATA_ROOT);
        const int i = launch_in(L, "frame-fault");
        REQUIRE(L.launch(i, *fx.host()));
        CHECK_FALSE(L.frame(i, fi));
        CHECK(L.at(i).status == InstrumentStatus::Quarantined);
        CHECK(L.at(i).fault_kind == FaultKind::Signal);
        CHECK(names_a_fault(L.at(i).status_text));
        refused(L, i);
        CHECK(count("throwing.cleanup") == 0);       // never touched again
        CHECK(count("throwing.destroy") == 0);
    }
    SUBCASE("memory fault in a background job: refused") {
        InstrumentLoader L(caps, CALIPER_TEST_DATA_ROOT);
        const int i = launch_in(L, "job-fault");
        REQUIRE(L.launch(i, *fx.host()));
        CHECK(L.frame(i, fi));
        REQUIRE(job->end.get() == JobResult::State::Failed);
        CHECK_FALSE(L.frame(i, fi));
        CHECK(L.at(i).fault_kind == FaultKind::Signal);
        refused(L, i);
    }
    SUBCASE("cleanup() throwing while restarting: quarantined again, destroy still owed") {
        InstrumentLoader L(caps, CALIPER_TEST_DATA_ROOT);
        const int i = launch_in(L, "frame");
        REQUIRE(L.launch(i, *fx.host()));
        CHECK_FALSE(L.frame(i, fi));
        setenv("CALIPER_THROWING_WHERE", "cleanup", 1);
        CHECK_FALSE(L.restart(i, *fx.host()));
        CHECK(L.at(i).status == InstrumentStatus::Quarantined);
        CHECK(L.at(i).status_text.find("crashed while restarting") !=
              std::string::npos);
        CHECK(L.at(i).fault_kind == FaultKind::Exception);
        CHECK(L.at(i).stale_instance != nullptr);
        CHECK(count("throwing.destroy") == 0);
        restart_ok(L, i);                            // destroy only, this time
        CHECK(count("throwing.cleanup") == 1);
        CHECK(count("throwing.destroy") == 1);
    }
    SUBCASE("destroy() throwing after initialize() returned false: quarantined") {
        InstrumentLoader L(caps, CALIPER_TEST_DATA_ROOT);
        const int i = launch_in(L, "refused-destroy");
        CHECK_FALSE(L.launch(i, *fx.host()));
        CHECK(L.at(i).status == InstrumentStatus::Quarantined);
        CHECK(L.at(i).fault_kind == FaultKind::Exception);
        CHECK(L.at(i).stale_instance == nullptr);
        CHECK(count("throwing.destroy") == 1);
    }
    // The close of the loader is the end of an instance that no restart() took.
    auto close_after_throw_in = [&](const char* where) {
        InstrumentLoader L(caps, CALIPER_TEST_DATA_ROOT);
        const int i = launch_in(L, where);
        if (L.launch(i, *fx.host())) CHECK_FALSE(L.frame(i, fi));
        REQUIRE(L.at(i).stale_instance != nullptr);
        CHECK(count("throwing.destroy") == 0);
        const auto abandoned = InstrumentLoader::abandoned_count();
        L.close_all();
        CHECK(L.count() == 0);
        CHECK(count("throwing.destroy") == 1);
        CHECK(InstrumentLoader::abandoned_count() == abandoned);
    };
    SUBCASE("close after an exception in frame(): cleanup and destroy") {
        close_after_throw_in("frame");
        CHECK(count("throwing.cleanup") == 1);
    }
    SUBCASE("close after an exception in initialize(): destroy only") {
        close_after_throw_in("initialize");
        CHECK(count("throwing.cleanup") == 0);
    }
    SUBCASE("cleanup() throwing while the loader closes: destroy all the same") {
        InstrumentLoader L(caps, CALIPER_TEST_DATA_ROOT);
        const int i = launch_in(L, "cleanup");
        REQUIRE(L.launch(i, *fx.host()));
        L.close_all();
        CHECK(count("throwing.cleanup") == 1);
        CHECK(count("throwing.destroy") == 1);
    }
    SUBCASE("close after a memory fault: the instance stays and is not called") {
        const auto abandoned = InstrumentLoader::abandoned_count();
        InstrumentLoader L(caps, CALIPER_TEST_DATA_ROOT);
        const int i = launch_in(L, "frame-fault");
        REQUIRE(L.launch(i, *fx.host()));
        CHECK_FALSE(L.frame(i, fi));
        CHECK(L.at(i).abandoned_instance != nullptr);
        L.close_all();
        CHECK(count("throwing.cleanup") == 0);
        CHECK(count("throwing.destroy") == 0);
        CHECK(InstrumentLoader::abandoned_count() == abandoned + 1);
    }
    SUBCASE("a loader entry that is not quarantined is not restartable") {
        InstrumentLoader L(caps, CALIPER_TEST_DATA_ROOT);
        const int i = launch_in(L, "none");
        CHECK_FALSE(L.restartable(i));               // Ready
        CHECK_FALSE(L.restart(i, *fx.host()));
        REQUIRE(L.launch(i, *fx.host()));
        CHECK_FALSE(L.restartable(i));               // Active
        CHECK_FALSE(L.restartable(-1));
        CHECK_FALSE(L.restartable(L.count()));
    }
    js.cancel_all_and_join();
    unsetenv("CALIPER_THROWING_WHERE");
    g_test_jobs = nullptr;
}

TEST_CASE("guard: concurrent guarded calls keep the guard armed for each other") {
    if (skip_deliberate_fault()) return;
    // Frame thread and job workers now guard at the same time. Once something
    // has displaced the guard's handlers (doctest around every case, Python's
    // faulthandler for an interpreter's lifetime) the re-arm is shared: the
    // call that finishes first must not restore the displacer while another
    // thread's guarded call is still running.
#ifndef _WIN32
    // Displace it here, so the case does not depend on which ran before it:
    // arm the guard, then install a handler over it. Reaching that handler
    // means a fault went unguarded; it ends the binary with a telling code.
    (void)guarded_call([] {});
    struct sigaction displacer {}, saved_segv {}, saved_bus {};
    displacer.sa_handler = [](int) { _exit(97); };
    sigemptyset(&displacer.sa_mask);
    sigaction(SIGSEGV, &displacer, &saved_segv);
    sigaction(SIGBUS, &displacer, &saved_bus);
#endif
    std::promise<void> b_in, a_in;
    std::thread b([&] {
        (void)guarded_call([&] {
            b_in.set_value();
            a_in.get_future().get();
        });
    });
    b_in.get_future().get();
    auto r = guarded_call([&] {
        a_in.set_value();
        b.join();  // B must leave its guard before A faults.
        volatile int* p = nullptr;
        *p = 1;                                      // A faults after B left
    });
#ifndef _WIN32
    sigaction(SIGSEGV, &saved_segv, nullptr);
    sigaction(SIGBUS, &saved_bus, nullptr);
#endif
    CHECK_FALSE(r.ok);
    CHECK(names_a_fault(r.fault));
}

#ifndef _WIN32
static char* fault_page = nullptr;

// The handler of doctest raises the signal again. A sanitizer then reports a deliberate
// fault with the IDs of the sender as its address on Linux. The default action has no report.
static void use_default_fault_action() {
    std::signal(SIGSEGV, SIG_DFL);
    std::signal(SIGBUS, SIG_DFL);
}

TEST_CASE("guard: the crash reporter of an embedder gets the address of a fault outside guarded regions") {
    if (skip_deliberate_fault()) return;
    const size_t bytes = size_t(sysconf(_SC_PAGESIZE));
    void* page = mmap(nullptr, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    REQUIRE(page != MAP_FAILED);
    fault_page = static_cast<char*>(page);
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        struct sigaction reporter {};
        reporter.sa_flags = SA_SIGINFO;
        reporter.sa_sigaction = [](int, siginfo_t* info, void*) { _exit(info->si_addr == fault_page ? 42 : 43); };
        sigemptyset(&reporter.sa_mask);
        sigaction(SIGSEGV, &reporter, nullptr);
        sigaction(SIGBUS, &reporter, nullptr);
        // The call arms the guard over the reporter. The fault is on a thread with no guarded call.
        (void)guarded_call([] { std::thread([] { *static_cast<volatile char*>(fault_page) = 1; }).join(); });
        _exit(1);
    }
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    munmap(page, bytes);
    REQUIRE(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) == 42);
}

TEST_CASE("guard: a fault outside any guarded region still terminates") {
    if (skip_deliberate_fault()) return;
    // Install-once must not swallow unguarded faults. A forked child arms the
    // guard with an ok call, then faults OUTSIDE guarded_call: the default
    // action, direct or through the guard, must end the child BY THE SIGNAL:
    // not an exit code (swallowed), not a timeout (looping). The child's stdio
    // goes to /dev/null, because the guard prints there too.
    pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        if (FILE* sink = std::fopen("/dev/null", "w")) {
            dup2(fileno(sink), 1);
            dup2(fileno(sink), 2);
        }
        use_default_fault_action();
        (void)guarded_call([] {});
        volatile int* p = nullptr;
        *p = 1;
        _exit(0);                                      // not reached
    }
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    CHECK(WIFSIGNALED(status));
    CHECK(expected_termination_signal(status));
}

TEST_CASE("guard: a host-internal job that faults still takes the process down") {
    if (skip_deliberate_fault()) return;
    // JobSystem::submit() is the host's own path and stays unguarded on
    // purpose: a host bug must fail loudly, not become a failed job. A forked
    // child arms the guard (so its handlers are in place and chaining), then
    // faults in an unguarded job. Exit code 3 would mean the guard caught it.
    pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        if (FILE* sink = std::fopen("/dev/null", "w")) {
            dup2(fileno(sink), 1);
            dup2(fileno(sink), 2);
        }
        use_default_fault_action();
        (void)guarded_call([] {});
        JobSystem js;
        uint64_t id = js.submit("host-internal", [](void*, const CaliperJobControl*) {
            volatile int* p = nullptr;
            *p = 1;
        }, nullptr);
        js.cancel_all_and_join(true);
        _exit(js.failed(id) ? 3 : 0);                // not reached
    }
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    CHECK(WIFSIGNALED(status));
    CHECK(expected_termination_signal(status));
}
#endif

TEST_CASE("loader: a configured process host never falls back to the app process") {
    InstrumentLoader loader({4, "0.6.0", {}}, CALIPER_TEST_DATA_ROOT);
    loader.set_process_factory([](InstrumentEntry&) -> std::unique_ptr<caliper_surface::Session> { return nullptr; });
    loader.scan(CALIPER_TEST_FIXTURES_DIR);
    const int instrument = loader.find("ai.caliperapp.test.throwing");
    REQUIRE(instrument >= 0);
    CHECK_FALSE(loader.launch(instrument, {}));
    CHECK(loader.at(instrument).status == InstrumentStatus::Failed);
    CHECK(loader.at(instrument).status_text == "Could not create an instrument process.");
    CHECK(loader.at(instrument).handle == nullptr);
    CHECK(loader.at(instrument).instance == nullptr);
}

namespace {

struct StalledCleanup final : caliper_surface::Session {
    void poll(InstrumentEntry& entry) override {
        if (entry.status == InstrumentStatus::Closing && reaped()) {
            entry.status = InstrumentStatus::Ready;
            entry.status_text.clear();
        }
    }
    void draw(InstrumentEntry&, const CaliperFrameInfo&) override {}
    void half_close() override { closing = true; }
    bool running() override { return !exited; }
    void kill_child() override { stopped = true; }
    bool reaped() override { return exited && services_closed; }
    bool waiting() const override { return waiting_for_frame; }
    bool captures_escape() const override { return false; }
    bool closing = false, stopped = false, exited = false, services_closed = true;
    bool waiting_for_frame = false;
};

}  // namespace

TEST_CASE("loader: Stop reaches a closing child after the workspace changes") {
    InstrumentLoader loader({4, "0.6.0", {}}, CALIPER_TEST_DATA_ROOT);
    StalledCleanup* child = nullptr;
    loader.set_process_factory([&](InstrumentEntry&) {
        auto session = std::make_unique<StalledCleanup>();
        child = session.get();
        return session;
    });
    const std::string id = "ai.caliperapp.test.throwing";
    loader.scan(CALIPER_TEST_FIXTURES_DIR);
    int active = loader.find(id);
    REQUIRE(loader.launch(active, {}));
    SUBCASE("Stop asks the child to clean up before a separate Stop can kill it") {
        REQUIRE(loader.stop_process(id));
        CHECK(child->closing);
        CHECK_FALSE(child->stopped);
        CHECK(loader.at(active).status == InstrumentStatus::Quarantined);
        CHECK_FALSE(loader.restartable(active));
        REQUIRE(loader.stop_process(id));
        CHECK(child->stopped);
        child->exited = true;
        loader.poll_processes();
        CHECK(loader.restartable(active));
    }
    SUBCASE("Stop refuses a child that exited while its app services close") {
        child->exited = true;
        child->services_closed = false;
        CHECK_FALSE(loader.stop_process(id));
        CHECK_FALSE(child->stopped);
        child->services_closed = true;
    }
    SUBCASE("a saved copy becomes available after the child exits") {
        if (!blueprint_runtime_available()) return;
        const auto workspace = caliper_test::unique_temp_path("caliper-process-catalog");
        const auto folder = workspace / "instruments" / "saved";
        std::filesystem::create_directories(folder);
        std::ofstream(folder / "saved.caliper.toml")
            << "[instrument]\nid=\"" << id << "\"\nname=\"A saved copy\"\nversion=\"1.0.0\"\n"
               "kind=\"blueprint\"\nblueprint=\"saved.blueprint.toml\"\n";
        std::ofstream(folder / "saved.blueprint.toml") << "caliper_blueprint = " << blueprint_format_version() << "\n";
        loader.set_workspace(workspace.string());
        REQUIRE(loader.rescan_workspace(&active) == 1);
        REQUIRE(loader.find(id) == active);
        REQUIRE(loader.at(active).process.get() == child);
        loader.teardown(active);
        REQUIRE(loader.rescan_workspace() == 1);
        REQUIRE(loader.stop_process(id));
        CHECK(child->stopped);
        child->exited = true;
        loader.poll_processes();
        REQUIRE(loader.find(id) >= 0);
        CHECK(loader.in_workspace(loader.find(id)));
        std::filesystem::remove_all(workspace);
    }
    SUBCASE("the next workspace has no copy of the instrument") {
        loader.close_all();
        loader.set_workspace("next-workspace");
        REQUIRE(loader.find(id) < 0);
        REQUIRE(loader.close_processes_for_quit());
        REQUIRE(loader.stop_process(id));
        CHECK(child->closing);
        CHECK(child->stopped);
        CHECK(loader.close_processes_for_quit());
        child->exited = true;
        CHECK_FALSE(loader.close_processes_for_quit());
        CHECK_FALSE(loader.stop_process(id));
    }
}

TEST_CASE("loader: launch refuses a faulted host until child reap and service completion") {
    int hosts_started = 0;
    InstrumentLoader loader({4, "0.6.0", {}}, CALIPER_TEST_DATA_ROOT);
    loader.set_process_factory([&](InstrumentEntry&) {
        ++hosts_started;
        auto session = std::make_unique<StalledCleanup>();
        session->waiting_for_frame = true;
        return session;
    });
    const std::string id = "ai.caliperapp.test.throwing";
    loader.scan(CALIPER_TEST_FIXTURES_DIR);
    int index = loader.find(id);
    REQUIRE(index >= 0);
    REQUIRE(loader.launch(index, {}));
    InstrumentEntry& faulted = loader.at(index);
    REQUIRE(faulted.process);
    auto& previous = static_cast<StalledCleanup&>(*faulted.process);
    faulted.status = InstrumentStatus::Quarantined;
    faulted.process_fault = true;
    previous.waiting_for_frame = false;
    previous.services_closed = false;

    // The faulted instrument starts its library again, whatever the page shows.
    for (bool on_page : {false, true}) CHECK(started_library(faulted, on_page) == faulted.dylib_path);
    int open_page_calls = 0;
    const auto open_page = [&] {
        ++open_page_calls;
        return loader.launch(index, {});
    };
    const auto check_refusal_during_cleanup = [&] {
        for (bool child_reaped : {false, true}) {
            CAPTURE(child_reaped);
            previous.exited = child_reaped;
            const LaunchOutcome refused = launch_library(loader, index, false, open_page);
            CHECK(refused.status == 409);
            CHECK(refused.body == "The previous instrument process is still closing.");
            CHECK(refused.code == caliper_codes::kAppLaunchRefused);
            REQUIRE(open_page_calls == 0);
            CHECK(hosts_started == 1);
        }
    };

    SUBCASE("the selected entry is quarantined") {
        check_refusal_during_cleanup();
        previous.services_closed = true;
    }
    SUBCASE("a catalog reset and scan select a ready entry with the same ID") {
        loader.close_all();
        REQUIRE(loader.closing_catalog_entries().size() == 1);
        CHECK(previous.closing);
        REQUIRE(loader.scan(CALIPER_TEST_FIXTURES_DIR) > 0);
        index = loader.find(id);
        REQUIRE(index >= 0);
        REQUIRE(loader.at(index).status == InstrumentStatus::Ready);
        REQUIRE_FALSE(loader.at(index).process);
        check_refusal_during_cleanup();
        previous.services_closed = true;
        loader.poll_processes();
        REQUIRE(loader.closing_catalog_entries().empty());
    }

    const LaunchOutcome launched = launch_library(loader, index, false, open_page);
    REQUIRE_MESSAGE(launched.status == 200, launched.body);
    CHECK(open_page_calls == 1);
    CHECK(hosts_started == 2);
    caliper_net::Json reply;
    std::string error;
    REQUIRE_MESSAGE(caliper_net::Json::parse(launched.body.data(), launched.body.size(), &reply, &error), error);
    const auto* status = reply.find("status");
    REQUIRE(status);
    CHECK(status->as_string() == "PENDING");
}

TEST_CASE("loader: relaunch waits for service cleanup after a clean child exit") {
    int hosts_started = 0;
    InstrumentLoader loader({4, "0.6.0", {}}, CALIPER_TEST_DATA_ROOT);
    loader.set_process_factory([&](InstrumentEntry&) {
        ++hosts_started;
        return std::make_unique<StalledCleanup>();
    });
    loader.scan(CALIPER_TEST_FIXTURES_DIR);
    const int index = loader.find("ai.caliperapp.test.throwing");
    REQUIRE(index >= 0);
    REQUIRE(loader.launch(index, {}));
    auto& entry = loader.at(index);
    auto* previous = static_cast<StalledCleanup*>(entry.process.get());
    REQUIRE(previous);

    previous->services_closed = false;
    loader.teardown(index);
    REQUIRE(previous->closing);
    previous->exited = true;
    loader.poll_processes();
    CHECK(entry.status == InstrumentStatus::Closing);
    CHECK_FALSE(started_library(entry, true));   // launch_library() refuses this status

    int open_page_calls = 0;
    const auto open_page = [&] {
        ++open_page_calls;
        return loader.launch(index, {});
    };
    const auto refused = launch_library(loader, index, false, open_page);
    CHECK(refused.status == 409);
    CHECK(refused.code == caliper_codes::kAppLaunchRefused);
    CHECK(open_page_calls == 0);
    REQUIRE_FALSE(loader.launch(index, {}));
    REQUIRE(entry.process.get() == previous);
    CHECK(hosts_started == 1);

    previous->services_closed = true;
    loader.poll_processes();
    CHECK(entry.status == InstrumentStatus::Ready);
    CHECK(entry.status_text.empty());
    CHECK_FALSE(entry.process);
    CHECK_FALSE(entry.process_fault);
    CHECK_FALSE(entry.dylib_path.empty());
    CHECK(started_library(entry, false) == entry.dylib_path);

    const auto launched = launch_library(loader, index, false, open_page);
    REQUIRE_MESSAGE(launched.status == 200, launched.body);
    CHECK(entry.status == InstrumentStatus::Active);
    CHECK(open_page_calls == 1);
    CHECK(hosts_started == 2);
    CHECK_FALSE(started_library(entry, true));    // the page shows it already
}
