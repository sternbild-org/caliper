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
// Shutdown cancels open cards and resolves queued calls with command.shutdown.
//
// A frame barrier stays at the front until readback succeeds or fails.
#include "protocol/limits.gen.h"
#include <core/commands/command.h>
#include <core/commands/registry.h>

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
    enum class Kind { invoke, approve, deny, reply };
    Kind kind = Kind::invoke;
    CommandInvocation invocation;  // for invoke
    std::string approval;          // for approve and deny
};

class CommandQueue {
public:
    struct Options {
        std::size_t max_waiting = caliper_limits::kCommandQueueMaxWaiting;
    };

    explicit CommandQueue(CommandRegistry& registry);
    CommandQueue(CommandRegistry& registry, Options options);
    ~CommandQueue();
    CommandQueue(const CommandQueue&) = delete;
    CommandQueue& operator=(const CommandQueue&) = delete;

    std::future<CommandResult> submit(CommandInvocation invocation);
    // A headless owner runs the earlier work first. A frame takes the next turn, but not for its own readback.
    CommandResult invoke(CommandInvocation invocation);
    void bind_to_current_thread(std::function<bool()> frame_ready = {});
    // A headless server with blocking clients needs an independent drain.
    void start_headless(std::function<void()> after_drain = {});
    // A token is available only inside a queue item on this sequence.
    const DrainToken& token() const;
    void check_sequence() const;
    // A local job wait reads the drain's records and can pump its replies.
    bool can_follow_job() const;
    // The caller can subscribe when it submits, before a fast job can finish.
    std::future<CommandResult> submit_following(CommandInvocation invocation);
    void post_reply(std::function<void()> reply);
    void job_ended(std::uint64_t job, const CommandResult& result);
    // A headless drain has no frame clock. Wait for work between replies.
    void wait_for_work();
    // Checkpoint only after a whole item, including its history and follow-ups.
    void on_applied(std::function<void(const DrainToken&)> applied) { applied_ = std::move(applied); }
    void on_shutdown(std::function<void()> stop) { stop_ = std::move(stop); }
    std::future<CommandResult> approve(std::string approval_id, bool follow = false);
    std::future<CommandResult> deny(std::string approval_id);

    // Runs up to `max` waiting items on the calling thread; returns how many ran.
    std::size_t drain(std::size_t max = std::numeric_limits<std::size_t>::max());

    // The item drain() runs next, or nothing when none waits or the queue is shut down.
    std::optional<QueuedItem> peek() const;

    void shutdown();
    bool is_shut_down() const;
    std::size_t waiting() const;
    std::optional<CommandResult> approval_outcome(const std::string& approval_id) const;
private:
    friend class CommandRegistry;
    enum class Kind { invoke, approve, deny, reply };
    struct Item {
        Kind kind = Kind::invoke;
        CommandInvocation invocation;
        std::string approval;
        std::promise<CommandResult> promise;
        bool follow = false;
        bool barrier = false;
        bool window_edit = false; // The person changes the workspace in the window. A later change stays behind it.
        bool reissue = true; // A queued approval can replace a stale card with a fresh request.
        std::function<void()> reply;
    };
    std::future<CommandResult> enqueue(Item item, std::size_t* position = nullptr);
    CommandResult decide(const std::string& id, bool allow, bool reissue);
    CommandResult synchronous(Item item);
    void check_owner();
    void finish_shutdown();

    CommandRegistry& registry_;
    Options options_;
    mutable std::mutex mutex_;
    std::thread::id owner_;
    DrainToken token_;
    std::thread headless_;
    bool draining_ = false;
    std::function<bool()> frame_ready_;
    std::deque<Item> items_;
    std::condition_variable changed_;
    std::function<void(const DrainToken&)> applied_;
    std::function<void()> stop_;
    // Only the drain resolves a job. A submission can have one local follower.
    std::map<std::uint64_t, std::promise<CommandResult>> followers_;
    bool closing_ = false;
    bool shut_ = false;
};

}  // namespace caliper_builder
