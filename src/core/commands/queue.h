#pragma once
// CommandQueue owns the order of commands, decisions and job replies.
// The frame thread owns the drain because it owns the renderer. A headless
// host uses one thread for the session. Workers use their inputs and private
// resources, report progress and post replies. Only the drain applies them.
//
// submit() may be called from any thread and returns a std::future of the
// result; it refuses with command.queue_full when 1024 items already wait.
// drain() runs the waiting items in submission order on the calling thread,
// at most `max` of them; the app calls it on the frame thread between frames.
// A command that needs approval answers at its first drain with the ID.
// Decisions enter the same queue and the registry publishes the outcome.
//
// The close of the queue is a queue item, thus it has one position in the
// order. It has these steps, and none of them waits on the session sequence:
// admission closes, the owner requests the end of each job, the drain applies
// the replies until no job is open, the owner joins the idle workers, each
// item that waited ends with command.shutdown, the owner states the end, and
// the queue is shut down when that drain is done.
// The reason for the order is that each accepted job owes its submitter one
// end, and a thread that draws frames cannot wait for a worker.
//
// A frame barrier stays at the front until readback succeeds or fails.
#include <core/commands/command.h>
#include <core/commands/registry.h>
#include <core/end.h>

#include <cstddef>
#include <cstdint>
#include <condition_variable>
#include <deque>
#include <future>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace caliper_builder {

class DrainToken {
    friend class CommandQueue;
    DrainToken() = default;
public:
    DrainToken(const DrainToken&) = delete;
    DrainToken& operator=(const DrainToken&) = delete;
};

// The item that drain() runs next: an invocation, or the person's decision on
// a pending approval, with its approval id.
struct QueuedItem {
    enum class Kind { invoke, approve, deny, reply, window, close };
    Kind kind = Kind::invoke;
    CommandInvocation invocation;  // for invoke
    std::string approval;          // for approve and deny
};

// The work that a session still owes when its queue closes. The queue calls
// each step on the session sequence.
struct CloseSteps {
    // Requests the end of each open job. A job that no worker took ends in
    // this call. It runs one time.
    std::function<void(const DrainToken&, const End&)> cancel;
    // True while a job is open. The drain asks after its replies.
    std::function<bool()> open;
    // Joins each worker. No job is open then, thus no join waits for work.
    std::function<void()> join;
    // States the end of the session to its readers, after the last job end
    // and before the queue is shut down.
    std::function<void(const DrainToken&, const End&)> ended;
};

class CommandQueue {
public:
    struct Options {
        std::size_t max_waiting = 1024;
    };

    explicit CommandQueue(CommandRegistry& registry);
    CommandQueue(CommandRegistry& registry, Options options);
    ~CommandQueue();
    CommandQueue(const CommandQueue&) = delete;
    CommandQueue& operator=(const CommandQueue&) = delete;

    std::future<CommandResult> submit(CommandInvocation invocation);
    // A window gesture with several immediate edits occupies one queue position.
    // Each edit goes through the registry. A refusal rolls back the gesture.
    std::future<CommandResult> submit_edits(std::vector<CommandInvocation> edits);
    // A headless owner runs the earlier work first. A frame takes the next turn, but not for its own readback.
    CommandResult invoke(CommandInvocation invocation);
    void bind_to_current_thread(std::function<bool(CommandOrigin)> frame_ready = {});
    // A headless server with blocking clients needs an independent drain.
    void start_headless(std::function<void()> after_drain = {});
    // A token is available only inside a queue item on this sequence.
    const DrainToken& token() const;
    void check_sequence() const;
    // A local job wait reads the drain's records and can pump its replies.
    bool can_follow_job() const;
    // Only an asynchronous read on a frame drain can leave a reply pending.
    bool can_suspend_read() const { return current_read_ != nullptr; }
    // A blocking client can wait for a reply only if a separate thread owns the drain.
    bool has_independent_drain() const;
    // The caller can subscribe when it submits, before a fast job can finish.
    std::future<CommandResult> submit_following(CommandInvocation invocation);
    void post_reply(std::function<void()> reply);
    void job_ended(std::uint64_t job, const CommandResult& result);
    // A headless drain has no frame clock. Wait for work between replies.
    void wait_for_work();
    // The number of the last completed command that is not a read (CommandResult::completed). A read does
    // not count, because page.snapshot is a read and would end its own wait. Only the drain changes it, and
    // the session reads it on the same sequence.
    std::uint64_t completed() const { return completed_; }
    // Checkpoint only after a whole item, including its history and follow-ups.
    void on_applied(std::function<void(const DrainToken&)> applied) { applied_ = std::move(applied); }
    void on_close(CloseSteps steps) { steps_ = std::move(steps); }
    CloseSteps& close_steps() { return steps_; }
    std::future<CommandResult> approve(std::string approval_id, bool follow = false);
    std::future<CommandResult> deny(std::string approval_id);

    // Runs up to `max` waiting items on the calling thread; returns how many ran.
    std::size_t drain(std::size_t max = std::numeric_limits<std::size_t>::max());

    // The item drain() runs next, or nothing when none waits or the queue is shut down.
    std::optional<QueuedItem> peek() const;

    // Starts the close with its reason. Only a queue item calls it, such as
    // the handler of session.close. Each later drain applies the replies of
    // the open jobs, and the drain that finds no open job completes the close.
    // False if a close already started. The first statement stands.
    bool close(const DrainToken&, End end);
    // Closes the queue and returns when the close is complete. The owner
    // drains here and waits for work between replies, thus
    // only an owner with no frame to draw calls it: a headless host, a test
    // or a destructor. A thread that is not the owner submits the close as a
    // queue item and waits for the owner to complete it.
    void shutdown(End end);
    bool is_closing() const;
    bool is_shut_down() const;
    // The reason of the close, from its start.
    std::optional<End> end() const;
    std::size_t waiting() const;
    std::optional<CommandResult> approval_outcome(const std::string& approval_id) const;
private:
    friend class CommandRegistry;
    friend class Session;
    using Kind = QueuedItem::Kind;
    struct Item {
        Kind kind = Kind::invoke;
        CommandInvocation invocation;
        std::vector<CommandInvocation> edits;
        std::string approval;
        std::promise<CommandResult> promise;
        bool synchronous = false;
        std::shared_ptr<std::atomic_bool> ready;
        std::function<std::optional<CommandResult>()> resume;
        bool follow = false;
        bool barrier = false;
        bool window_edit = false; // The person changes the workspace in the window. A later change stays behind it.
        bool reissue = true; // A queued approval can replace a stale card with a fresh request.
        std::function<void()> reply;
        std::optional<End> end;  // for close
        // Only the in-process session can supply a window action. No wire invocation carries one.
        std::function<Error()> window;
    };
    std::future<CommandResult> enqueue(Item item, std::size_t* position = nullptr);
    CommandResult decide(const std::string& id, bool allow, bool reissue);
    CommandResult synchronous(Item item);
    void check_owner();
    void start_close(End end);
    void finish_close();

    CommandRegistry& registry_;
    Options options_;
    mutable std::mutex mutex_;
    std::thread::id owner_;
    DrainToken token_;
    std::thread headless_;
    bool draining_ = false;
    std::function<bool(CommandOrigin)> frame_ready_;
    Item* current_read_ = nullptr;  // Borrowed on the drain thread during dispatch.
    std::deque<Item> items_;
    // Each condition has its own variable, thus a wakeup cannot go to a thread that waits for the other.
    std::condition_variable work_changed_;   // An item waits, or the queue is shut down.
    std::condition_variable close_changed_;  // The queue is shut down.
    std::function<void(const DrainToken&)> applied_;
    std::uint64_t completed_ = 0;
    CloseSteps steps_;
    // Only the drain resolves a job. A submission can have one local follower.
    std::map<std::uint64_t, std::promise<CommandResult>> followers_;
    // Set at the start of the close. Admission is closed from then on.
    std::optional<End> closing_;
    // The commands and decisions that waited at the start of the close. They
    // end with command.shutdown after the last job end.
    std::deque<Item> refused_;
    // Set when the drain that completed the close is done. The owner stated
    // the end before that, thus each reader can have it.
    bool shut_ = false;
};

}  // namespace caliper_builder
