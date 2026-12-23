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
//
// The drain is the owner of each job, and it states each end one time, with
// the reason in the field `end` of the job event. At the close of the queue
// the drain withdraws each leg that waits for the worker, requests the end
// of each open job and joins the worker only after the last reply. A job past
// its commit point completes on the worker, because the drain does no file
// access and cannot wait for a lock.
#include "core/jobs/job_control.h"
#include "core/loaders/store.h"
#include "core/session/claims.h"
#include "core/session/events.h"
#include "core/session/session.h"

#include <condition_variable>
#include <deque>
#include <map>
#include <thread>
#include <tuple>
#include <type_traits>

namespace caliper_builder {

// A worker owns values and handles. A shared input must be immutable.
template<class T> constexpr bool job_input = !std::is_pointer_v<T> && !std::is_reference_v<T>;
template<class T> constexpr bool job_input<std::shared_ptr<T>> = std::is_const_v<T>;
template<class T> constexpr bool job_input<std::reference_wrapper<T>> = false;

class CommandJobs {
public:
    using Worker = std::function<void(std::function<void()>)>;
    CommandJobs(Session::Impl& session, CommandQueue& queue, EventRing& ring, std::function<bool()> critical_pressure,
                Worker worker, std::optional<StoreWriter> writer);
    ~CommandJobs();
    using WriterSlot = std::optional<StoreWriter>;
    struct Reply : CommandOutput {
        Reply() = default;
        Reply(CommandOutput out) : CommandOutput(std::move(out)) {}
        std::function<void(const DrainToken&, Session::Impl&, CommandOutput&)> apply;
    };
    template<class Gather, class F, class... A>
    CommandOutput prepare(const DrainToken& token, const CommandContext& ctx, Gather gather, F function, A... args) {
        // Retain only the request and its approval. The previous job can change
        // the document, history or store before the drain grants this job.
        static_assert(std::is_empty_v<Gather> && std::is_empty_v<F>, "Job functions cannot capture the session");
        static_assert(((std::is_arithmetic_v<A> || std::is_member_function_pointer_v<A>) && ...),
                      "Only operation selectors and scalar arguments can precede the grant");
        auto digest = ctx.approved_digest ? std::make_optional(*ctx.approved_digest) : std::nullopt;
        return admit(token, ctx, ctx.descriptor.claims, {}, [inv = ctx.invocation, descriptor = ctx.descriptor, digest = std::move(digest),
                                  gather, function, args...](const DrainToken& turn, Session::Impl& owner) {
            const CommandContext request{inv, descriptor, false, digest ? &*digest : nullptr, nullptr, {}, &turn};
            return make_work(gather(turn, owner, request, args...), function);
        });
    }
    // A read for a frame takes no claim and has no command receipt or tray entry.
    // The worker owns the input. Only the drain calls done, also on shutdown.
    void read(std::function<void(JobControl&)> work, std::function<void(Error)> done);
    // Whether `caller` can cancel this job (CommandOwner). An unknown job
    // refuses nobody, because cancel() then does nothing.
    bool allows(std::uint64_t id, const CommandInvocation& caller) const;
    bool cancel(const DrainToken&, std::uint64_t id);
    // A move can run several worker legs interleaved with drain turns.
    CommandOutput prepare_history(const DrainToken& token, const CommandContext& ctx,
                                  const ResourceClaims& claims, JobPlan plan) {
        return admit(token, ctx, claims, std::move(plan), {});
    }
    std::optional<ClaimHolder> holder(const ResourceClaims& claims) const {
        queue_.check_sequence();
        return claims_.holder(claims);
    }
    bool active() const { queue_.check_sequence(); return jobs_.size() != finished_.size(); }
    void clear_finished();
    CommandResult follow(CommandResult receipt);

private:
    struct Job;
    struct Work {
        std::function<Reply(JobControl&)> run;
        // The slot shares the lifetime of its tuple. Only the drain moves
        // the handle, before dispatch and after a reply or withdrawal.
        std::shared_ptr<WriterSlot> writer;
    };
    using GatherInputs = std::function<Work(const DrainToken&, Session::Impl&)>;
    template<class... T, class F>
    static Work make_work(std::tuple<T...> inputs, F function) {
        static_assert((job_input<T> && ...), "A job must own its inputs or hold immutable snapshots");
        using Inputs = std::tuple<T...>;
        auto data = std::make_shared<Inputs>(std::move(inputs));
        if constexpr ((std::is_same_v<WriterSlot, T> || ...)) {
            // Keep the tuple intact so an exception cannot consume the writer.
            Reply (*task)(Inputs&, JobControl&) = function;
            return {[data, task](JobControl& c) { return task(*data, c); },
                    std::shared_ptr<WriterSlot>(data, &std::get<WriterSlot>(*data))};
        } else {
            Reply (*task)(Inputs, JobControl&) = function;
            return {[data, task](JobControl& c) { return task(std::move(*data), c); }, {}};
        }
    }
    CommandOutput admit(const DrainToken&, const CommandContext&, const ResourceClaims&, JobPlan, GatherInputs);
    void cancel_all(const DrainToken&, const End& end);
    void join();
    void work();
    void post(Job& job);
    void run(std::uint64_t id);
    Error run_leg(Job& job, const JobLeg& leg);
    bool withdraw(Job& job);
    void advance(Job& job, Error fault, bool at_admission);
    void publish(Job& job, JobState state, std::shared_ptr<const CommandResult> result = nullptr);
    void remove(Job& job);
    void finish(Job& job, Reply out);

    Session::Impl& session_; // Only the drain passes it to gather and apply.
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
    // The reason of the close of the queue, from its start. No job that
    // waits for its claims starts after that.
    std::optional<End> closing_;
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
