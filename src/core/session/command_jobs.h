#pragma once
// The session owns one worker because workspace writes and loader runs
// share a store. Only the drain applies replies. Errors and cancellation
// end the same job record that clients see in the workspace snapshot.
#include "core/jobs/job_control.h"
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
                Worker worker);
    ~CommandJobs();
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
        return admit(token, ctx, [inv = ctx.invocation, descriptor = ctx.descriptor, digest = std::move(digest),
                                  gather, function, args...](const DrainToken& turn, Session::Impl& owner) {
            const CommandContext request{inv, descriptor, false, digest ? &*digest : nullptr, nullptr, {}, &turn};
            return make_work(gather(turn, owner, request, args...), function);
        });
    }
    bool cancel(const DrainToken&, std::uint64_t id);
    // A job reserves its resource from admission through its reply. The
    // serial worker can wait behind it. A frame writer must refuse instead.
    Error conflict(const DrainToken&, CommandJob resource) const;
    bool active() const { queue_.check_sequence(); return jobs_.size() != finished_.size(); }
    void clear_finished();
    CommandResult follow(CommandResult receipt);

private:
    struct Job;
    using Work = std::function<Reply(JobControl&)>;
    using GatherInputs = std::function<Work(const DrainToken&, Session::Impl&)>;
    template<class... T, class F>
    static Work make_work(std::tuple<T...> inputs, F function) {
        static_assert((job_input<T> && ...), "A job must own its inputs or hold immutable snapshots");
        using Inputs = std::tuple<T...>;
        Reply (*task)(Inputs, JobControl&) = function;
        // The scheduler copies a callable. Only the worker consumes the tuple.
        return [data = std::make_shared<Inputs>(std::move(inputs)), task](JobControl& control) {
            return task(std::move(*data), control);
        };
    }
    CommandOutput admit(const DrainToken&, const CommandContext&, GatherInputs);
    void grant(const DrainToken&);
    void execute(Job&);
    void stop();
    void run();
    void publish(Job& job, JobState state, std::shared_ptr<const CommandResult> result = nullptr);
    void remove(Job& job);
    void finish(const DrainToken&, Job& job, Reply out);

    Session::Impl& session_; // Only the drain passes it to gather and apply.
    CommandQueue& queue_;
    EventRing& ring_;
    std::function<bool()> critical_pressure_;
    // Jobs retain a stable address until the drain removes their tray entry.
    std::map<std::uint64_t, std::unique_ptr<Job>> jobs_;
    std::deque<std::uint64_t> finished_;
    std::deque<Job*> waiting_; // Only the drain grants a turn after the preceding reply.
    Job* active_ = nullptr;
    Worker manual_;
    std::shared_ptr<std::function<void()>> manual_leg_; // The drain can withdraw an unstarted leg.
    std::mutex mutex_;
    std::condition_variable changed_;
    Job* ready_ = nullptr; // The one granted job that the worker has yet to take.
    bool stopping_ = false;
    std::thread worker_;
};

}  // namespace caliper_builder
