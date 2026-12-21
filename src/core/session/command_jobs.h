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
    CommandJobs(Session::Impl& session, CommandQueue& queue, EventRing& ring, std::function<bool()> critical_pressure);
    ~CommandJobs();
    struct Reply : CommandOutput {
        Reply() = default;
        Reply(CommandOutput out) : CommandOutput(std::move(out)) {}
        std::function<void(const DrainToken&, Session::Impl&, CommandOutput&)> apply;
    };
    template<class... T, class F>
    CommandOutput prepare(const DrainToken& token, const CommandContext& ctx, std::tuple<T...> inputs, F function) {
        static_assert((job_input<T> && ...), "A job must own its inputs or hold immutable snapshots");
        // Conversion to a function pointer rejects every capturing lambda.
        using Inputs = std::tuple<T...>;
        Reply (*task)(Inputs, JobControl&) = function;
        // The command continuation is copyable. Only the worker consumes the tuple.
        return admit(token, ctx, [data = std::make_shared<Inputs>(std::move(inputs)), task](JobControl& control) {
            return task(std::move(*data), control);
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
    CommandOutput admit(const DrainToken&, const CommandContext&, Work);
    void stop();
    void run();
    void publish(Job& job, JobState state, std::shared_ptr<const CommandResult> result = nullptr);
    void remove(Job& job);
    void finish(const DrainToken&, Job& job, Reply out);

    Session::Impl& session_; // Only finish supplies this reference to the apply function.
    CommandQueue& queue_;
    EventRing& ring_;
    std::function<bool()> critical_pressure_;
    // Jobs retain a stable address until the drain removes their tray entry.
    std::map<std::uint64_t, std::unique_ptr<Job>> jobs_;
    std::deque<std::uint64_t> finished_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Job*> waiting_;
    bool stopping_ = false;
    std::thread worker_;
};

}  // namespace caliper_builder
