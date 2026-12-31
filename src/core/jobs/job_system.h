#pragma once
// JobSystem owns the worker list. Worker faults become job failures. Each job
// serializes its progress and end before it releases its last worker reference.
#include "core/end.h"
#include "core/jobs/job_events.h"
#include <caliper/services/jobs_v1.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace caliper_builder { class JobControl; }

namespace caliper_host {

// The Jobs tray removes this prefix to show the failure reason.
inline constexpr char kJobFailurePrefix[] = "failed: ";

// The host and the worker share the interrupt for the lifetime of one submission.
// A host without a job system can run the same work directly.
struct HostJob {
    std::shared_ptr<caliper_builder::JobControl> control;
    std::function<caliper_builder::EndReason(caliper_builder::JobControl*)> work;

    caliper_builder::EndReason operator()() const { return work(control.get()); }
};

// The instrument a guarded job runs for (submit_guarded). The loader makes one
// per instrument instance and puts it in scope around every call into the
// instance (JobOwnerScope); a jobs.v1 submit made inside such a call carries it
// to the worker. A fault there is recorded here, and the loader quarantines the
// instance on its own thread before calling it again — a worker never touches
// loader state. Shared ownership: a worker that outlives the instance still
// writes somewhere valid.
class JobOwner {
public:
    // First fault wins (later ones are still reported per job on stderr).
    void record_fault(const std::string& label, const std::string& fault);
    bool faulted() const { return faulted_.load(std::memory_order_acquire); }
    // e.g. "background job \"train\": SIGSEGV (invalid memory access)"
    std::string fault() const;

private:
    mutable std::mutex mu_;
    std::string fault_;
    std::atomic<bool> faulted_{false};
    friend class JobSystem;
    bool closing_ = false;  // Under the mutex of the host job system.
};

// Puts `owner` in scope on this thread for jobs.v1 submissions; restores the
// previous one on exit (scopes nest). `owner` must outlive the scope — it is
// held by address, so a per-frame scope costs no refcount traffic.
class JobOwnerScope {
public:
    explicit JobOwnerScope(const std::shared_ptr<JobOwner>& owner);
    ~JobOwnerScope();
    JobOwnerScope(const JobOwnerScope&) = delete;
    JobOwnerScope& operator=(const JobOwnerScope&) = delete;

    // The owner a submission on this thread is attributed to; null outside
    // any scope (a thread the instrument made itself, an embedder's own call).
    static std::shared_ptr<JobOwner> current();

private:
    const std::shared_ptr<JobOwner>* prev_;
};

// Thread-per-job v1 (docs/instruments/services/caliper-jobs-v1.md), the pattern
// extracted from an earlier instrument's train_engine (atomic stop flag polled
// by the loop; state published under a mutex). Two ways in:
//   submit()          host-internal work: trusted, NOT crash-guarded, so a
//                     fault in it still takes the host down (fail loudly). A
//                     C++ exception does not: it is caught on the worker,
//                     recorded as the job's failure, surfaced via views().
//   submit_guarded()  caliper.jobs.v1 (instrument code): fn runs under the
//                     crash guard, so a fault or an exception fails the job
//                     with the guard's reason, and the submitting instrument's
//                     JobOwner (if one was in scope) is told.
class JobSystem {
public:
    // Ctor + dtor are out-of-line: member jobs_ holds unique_ptr<Job> and Job
    // is only forward-declared here, so any inline special member that could
    // destroy jobs_ (ctor rollback, dtor) needs Job complete — which it is at
    // the .cpp definition point. The destructor joins each worker.
    JobSystem();
    ~JobSystem();

    // Bind before submissions for a workspace. A job retains its original
    // destination because the next workspace has an independent event stream.
    void set_events(std::weak_ptr<caliper_builder::JobEventSink> events);

    // A nonzero ID can also name an entry that failed before its function ran.
    uint64_t submit(std::string label, CaliperJobFn fn, void* user);
    struct Submission {
        uint64_t id;
        // A refusal can have an ID so the Jobs panel can show the reason.
        // A refused submission never calls its function.
        std::string refusal;
    };
    Submission submit(std::string label, std::function<void()> fn);
    Submission submit(std::string label, HostJob job);
    // Attributed to JobOwnerScope::current() on the calling thread.
    uint64_t submit_guarded(std::string label, CaliperJobFn fn, void* user);
    void     request_cancel(uint64_t id);
    bool     is_running(uint64_t id) const;
    bool     failed(uint64_t id) const;    // a refusal or a worker failure; the message gives the reason
    float    progress_of(uint64_t id) const;

    struct JobView {
        uint64_t id = 0;
        std::string label;
        float progress = 0.0f;
        std::string message;
        bool running = false;
        bool failed = false;
        bool cancelled = false;  // only a terminal view confirms cancellation
    };
    static void order_views(std::vector<JobView>& views);
    std::vector<JobView> views() const;   // running jobs first, then recent

    // Read the next local job in ID order. Limit each string to text_bytes.
    std::optional<JobView> next_local_view(uint64_t after, std::size_t text_bytes) const;

    // Mirror a remote job under an app ID. Only a running view can change.
    // update_remote_view returns the cancellation request for the child.
    uint64_t add_remote_view(JobView view);
    bool update_remote_view(uint64_t id, JobView view);
    void disconnect_remote_view(uint64_t id);

    // Drop finished entries from the list (the Jobs panel's "clear" button).
    // Finished threads are joined before their Job is destroyed; running jobs
    // are untouched.
    void clear_finished();

    // Join the threads of jobs whose fn has returned, keeping their entries
    // (so the panel still shows them). submit() and views() do this on the
    // host's behalf every call, so a finished worker never lingers unjoined
    // until someone presses "clear". Returns how many were joined.
    int reap_finished();

    // Close admission for one instrument. The frame can release its
    // instance when this returns true. Other owners remain open.
    bool close_owner(const std::shared_ptr<JobOwner>& owner);
    // Stop admission and request cancellation. The frame thread can
    // continue to draw until all local callbacks return and publish.
    void cancel_all();
    bool workers_pending();
    // A blocking owner joins outside the job list lock. An instrument
    // child keeps the final views for its last publication and stays closed.
    void cancel_all_and_join(bool keep_finished = false);

private:
    struct Job;
    struct RemoteJob {
        JobView view;
        bool cancel_requested = false;
        std::unique_ptr<caliper_builder::JobPublication> events;
        caliper_builder::EndReason cancel_reason = caliper_builder::EndReason::cancelled;
    };
    static JobView view_of(const Job& job, std::size_t text_bytes = std::string::npos);
    Submission start(std::string label, std::function<void(const CaliperJobControl*)> fn,
                     bool guarded, std::shared_ptr<JobOwner> owner,
                     std::shared_ptr<caliper_builder::JobControl> control = {});
    Job* find(uint64_t id) const;         // caller holds mutex_
    int  reap_finished_locked();          // caller holds mutex_
    mutable std::mutex mutex_;
    std::weak_ptr<caliper_builder::JobEventSink> events_;
    std::vector<std::unique_ptr<Job>> jobs_;
    std::map<uint64_t, RemoteJob> remote_jobs_;
    bool stopped_ = false;
};

} // namespace caliper_host
