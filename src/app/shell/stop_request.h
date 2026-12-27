// A stop request ends a frame loop at its next frame. SignalStop adapts the
// signals that end the process to one.
#pragma once

#include "core/platform/signal_handler.h"

#include <atomic>
#include <memory>
#include <vector>

namespace caliper_host {

// Any thread and any signal handler can make the request, and the thread of
// the frame loop reads it. The C runtime of Windows runs a signal handler on
// another thread, thus a volatile flag is not enough. The request carries no other data, thus it orders
// no other memory.
class StopRequest {
public:
    void request() noexcept { requested_.store(true, std::memory_order_relaxed); }
    bool requested() const noexcept { return requested_.load(std::memory_order_relaxed); }

private:
    // A signal handler can use an atomic object only when it is lock-free.
    static_assert(std::atomic<bool>::is_always_lock_free, "a signal handler makes the stop request");
    std::atomic<bool> requested_{false};
};

// While this object exists, each of its signals makes the request. The
// destructor puts the earlier actions back. A process has one handler for
// each signal, thus only one object exists at a time.
class SignalStop {
public:
    explicit SignalStop(const std::vector<int>& signals);
    ~SignalStop();
    SignalStop(const SignalStop&) = delete;
    SignalStop& operator=(const SignalStop&) = delete;

    const StopRequest& request() const;

private:
    std::vector<std::shared_ptr<const caliper::platform::SignalAction>> previous_;
};

}  // namespace caliper_host
