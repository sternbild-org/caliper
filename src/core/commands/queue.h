#pragma once
// CommandQueue: brings invocations from any thread to the thread that drains
// the queue (design/command-layer.md, Threads and the queue).
//
// submit() may be called from any thread and returns a std::future of the
// result; it refuses with command.queue_full when 1024 items already wait.
// drain() runs the waiting items in submission order on the calling thread,
// at most `max` of them; the app calls it on the frame thread between frames.
// A command that needs approval answers at its first drain with the ID.
// Decisions enter the same queue and the registry publishes the outcome.
// Shutdown cancels open cards and resolves queued calls with command.shutdown.
//
// peek() tells what drain() runs next without running it, so that an app can
// choose where to run it: the app runs a long command, such as loader.run, on
// a worker with drain(1) while its frame thread leaves the queue alone, and
// waits for a frame to be read back before it drains capture.frame
// (src/app/builder/app_session.h). Only the draining side may rely on the
// answer, since only drain(), reject_next() and shutdown() remove an item.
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

namespace caliper_builder {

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
        std::size_t max_waiting = 1024;
    };

    explicit CommandQueue(CommandRegistry& registry);
    CommandQueue(CommandRegistry& registry, Options options);
    ~CommandQueue();
    CommandQueue(const CommandQueue&) = delete;
    CommandQueue& operator=(const CommandQueue&) = delete;

    std::future<CommandResult> submit(CommandInvocation invocation);
    // The caller can subscribe when it submits, before a fast job can finish.
    std::future<CommandResult> submit_following(CommandInvocation invocation);
    void post_reply(std::function<void()> reply);
    void job_ended(std::uint64_t job, const CommandResult& result);
    // A headless drain has no frame clock. Wait for work between replies.
    void wait_for_work();
    void on_shutdown(std::function<void()> stop) { stop_ = std::move(stop); }
    std::future<CommandResult> approve(std::string approval_id, bool follow = false);
    std::future<CommandResult> deny(std::string approval_id);

    // Runs up to `max` waiting items on the calling thread; returns how many ran.
    std::size_t drain(std::size_t max = std::numeric_limits<std::size_t>::max());

    // The item drain() runs next, or nothing when none waits or the queue is shut down.
    std::optional<QueuedItem> peek() const;

    // A refused worker cancels its card with the actual failure.
    void reject_next(Error error);

    void shutdown();
    bool is_shut_down() const;
    std::size_t waiting() const;
    std::optional<CommandResult> approval_outcome(const std::string& approval_id) const;
private:
    enum class Kind { invoke, approve, deny, reply };
    struct Item {
        Kind kind = Kind::invoke;
        CommandInvocation invocation;
        std::string approval;
        std::promise<CommandResult> promise;
        bool follow = false;
        std::function<void()> reply;
    };
    std::future<CommandResult> enqueue(Item item);

    CommandRegistry& registry_;
    Options options_;
    mutable std::mutex mutex_;
    std::deque<Item> items_;
    std::condition_variable changed_;
    std::function<void()> stop_;
    // Only the drain resolves a job. A submission can have one local follower.
    std::map<std::uint64_t, std::promise<CommandResult>> followers_;
    bool shut_ = false;
};

}  // namespace caliper_builder
