// Cancels an instrument query or its wait for the store lock.
#pragma once

#include <caliper/arrow_c.h>
#include "core/stores/store_lock.h"

#include <functional>
#include <mutex>

namespace caliper_host {

// The service lane cancels this token on close or timeout. Keep it alive until
// its worker exits. Cancellation stays set for the lifetime of the lane.
class RemoteQueryCancellation {
public:
    void cancel() {
        std::lock_guard lock(mutex_);
        cancelled_ = true;
        if (turn_) turn_->stop();
        if (interrupt_) interrupt_(connection_);
    }

    bool cancelled() {
        std::lock_guard lock(mutex_);
        return cancelled_;
    }

    // Wait for the store lock. False after a cancellation, which also ends the wait. The lane has
    // one worker, so one turn waits at a time.
    bool wait_for(StoreLock::Turn& turn) {
        {
            std::lock_guard lock(mutex_);
            if (cancelled_) return false;
            turn_ = &turn;
        }
        const bool mine = turn.wait();
        std::lock_guard lock(mutex_);
        turn_ = nullptr;
        return mine && !cancelled_;
    }

private:
    friend class RemoteQueryScope;

    std::mutex mutex_;
    bool cancelled_ = false;
    StoreLock::Turn* turn_ = nullptr;
    void* connection_ = nullptr;
    void (*interrupt_)(void*) = nullptr;
};

inline constexpr const char* kRemoteQueryCancelled = "The instrument service query was cancelled.";

// The consumer finishes with the stream before it returns. It can release
// the stream. On failure it sets error and returns false. It cannot call
// back into the store.
using RemoteArrowConsumer = std::function<bool(ArrowArrayStream&, std::string& error, size_t& remaining)>;

}  // namespace caliper_host
