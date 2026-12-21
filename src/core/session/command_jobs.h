#pragma once
// The session owns one worker because workspace writes and loader runs
// share a store. Only the drain applies replies. Errors and cancellation
// end the same job record that clients see in the workspace snapshot.
#include "core/jobs/job_control.h"
#include "core/session/events.h"

#include <condition_variable>
#include <deque>
#include <map>
#include <thread>

namespace caliper_builder {

class CommandJobs {
public:
    CommandJobs(CommandQueue& queue, EventRing& ring, std::function<bool()> critical_pressure);
    ~CommandJobs();
    using Work = std::function<CommandOutput(JobControl&)>;
    CommandOutput prepare(const CommandContext& context, Work work);
    bool cancel(std::uint64_t id);
    // A job reserves its resource from admission through its reply. The
    // serial worker can wait behind it. A frame writer must refuse instead.
    Error conflict(CommandJob resource) const;
    bool active() const { return jobs_.size() != finished_.size(); }
    void clear_finished();
    CommandResult follow(CommandResult receipt);

private:
    struct Job;
    void stop();
    void run();
    void publish(Job& job, JobState state, std::shared_ptr<const CommandResult> result = nullptr);
    void remove(Job& job);
    void finish(Job& job, CommandOutput out);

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
