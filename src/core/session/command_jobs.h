#pragma once
// CommandJobs: the jobs of the command path of one session.
//
// The drain accepts a job, decides its claims, applies each reply and owns
// the tray records. A job starts when the claim table grants its claims
// (claims.h), and its claims end with its reply. A worker runs only the legs
// of granted jobs and posts a reply, also on an error. The session has one
// worker thread, and the claims give the order, so the worker count is only
// a capacity. A cancellation of a job that no worker took ends that job on
// the drain at once. Errors and cancellation end the same job record that
// clients see in the workspace snapshot.
#include "core/jobs/job_control.h"
#include "core/loaders/store.h"
#include "core/session/claims.h"
#include "core/session/events.h"

#include <condition_variable>
#include <deque>
#include <map>
#include <thread>

namespace caliper_builder {

// What a worker leg can use besides its own inputs. The store writer is
// present only in a job whose claims hold the writer of the loader store in
// exclusive mode. Thus a write to the store without that claim has no handle
// to write with.
struct JobTools {
    JobControl& control;
    StoreWriter* writer = nullptr;
    // A leg of a job without the claim fails as a handler fault.
    StoreWriter& store() const {
        if (!writer) throw std::logic_error("The job does not hold the writer of the loader store.");
        return *writer;
    }
};

class CommandJobs {
public:
    // Runs worker tasks. The default is the one worker thread of the session.
    // A test gives a manual worker and runs each task at the point that its
    // interleaving needs.
    using Worker = std::function<void(std::function<void()>)>;

    // `writer` is the one writer of the loader store of the session. The
    // jobs lend it to the job that holds the claim, from grant to reply.
    CommandJobs(CommandQueue& queue, EventRing& ring, std::function<bool()> critical_pressure, Worker worker = {},
                std::optional<StoreWriter> writer = {});
    ~CommandJobs();
    using Work = std::function<CommandOutput(JobControl&)>;
    // A job with one worker leg and the claims of its command row.
    CommandOutput prepare(const CommandContext& context, Work work);
    // A job with one worker leg that writes to the loader store. The row of
    // its command must claim the store writer.
    using StoreWork = std::function<CommandOutput(StoreWriter&, JobControl&)>;
    CommandOutput prepare_store(const CommandContext& context, StoreWork work);
    // A job with a plan. The drain calls the plan when the claims are granted
    // and after each leg, until the plan gives the end.
    CommandOutput prepare(const CommandContext& context, const ResourceClaims& claims, JobPlan plan);
    // Whether `caller` can cancel this job (CommandOwner). An unknown job
    // refuses nobody, because cancel() then does nothing.
    bool allows(std::uint64_t id, const CommandInvocation& caller) const;
    bool cancel(std::uint64_t id);
    // The open job that an immediate command with these claims must name.
    std::optional<ClaimHolder> holder(const ResourceClaims& claims) const { return claims_.holder(claims); }
    bool active() const { return jobs_.size() != finished_.size(); }
    void clear_finished();
    CommandResult follow(CommandResult receipt);

private:
    struct Job;
    CommandOutput one_leg(const CommandContext& context, std::function<CommandOutput(JobTools&)> work);
    void stop();
    void work();
    void post(Job& job);
    void run(std::uint64_t id);
    Error run_leg(Job& job, const JobLeg& leg);
    bool withdraw(Job& job);
    void advance(Job& job, Error fault, bool at_admission);
    void publish(Job& job, JobState state, std::shared_ptr<const CommandResult> result = nullptr);
    void remove(Job& job);
    void finish(Job& job, CommandOutput out);

    CommandQueue& queue_;
    EventRing& ring_;
    std::function<bool()> critical_pressure_;
    Worker worker_;
    // Jobs retain a stable address until the drain removes their tray entry.
    std::map<std::uint64_t, std::unique_ptr<Job>> jobs_;
    std::deque<std::uint64_t> finished_;
    ClaimTable claims_;
    // Present while no job holds it. Only the drain moves it.
    std::optional<StoreWriter> writer_;
    // The drain refuses new legs after the stop and runs a remaining leg itself.
    bool stopped_ = false;
    std::mutex mutex_;
    std::condition_variable changed_;
    // Granted jobs whose next leg no worker took yet. The mutex orders a
    // worker that takes a job against a cancellation that withdraws it.
    std::map<std::uint64_t, Job*> ready_;
    std::deque<std::function<void()>> tasks_;
    bool stopping_ = false;
    std::thread thread_;
};

}  // namespace caliper_builder
