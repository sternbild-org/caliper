// StoreLock gives each caller access to a DuckDB store in request order.
#pragma once

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>

namespace caliper_host {

// The lock of a DuckDB store. It serves the threads in the order in which they come. A std::mutex
// has no order: a thread that releases it and locks it again at once wins against a thread that
// waits, so a loop of writes or reads keeps every other thread out until it ends.
class StoreLock {
public:
    // A place in the order, from its construction to its end. The lock belongs to the first place.
    class Turn {
    public:
        explicit Turn(StoreLock& lock) : lock_(lock) {
            std::lock_guard guard(lock_.mutex_);
            lock_.turns_.push_back(this);
        }
        ~Turn() {
            std::lock_guard guard(lock_.mutex_);
            auto& turns = lock_.turns_;
            turns.erase(std::find(turns.begin(), turns.end(), this));
            if (!turns.empty()) turns.front()->wake_.notify_one();
        }
        Turn(const Turn&) = delete;
        Turn& operator=(const Turn&) = delete;

        // Wait for the lock. False when stop() ended the wait first.
        bool wait() {
            std::unique_lock guard(lock_.mutex_);
            wake_.wait(guard, [this] { return stopped_ || lock_.turns_.front() == this; });
            return lock_.turns_.front() == this;
        }
        // End the wait of this turn, from any thread.
        void stop() {
            std::lock_guard guard(lock_.mutex_);
            stopped_ = true;
            wake_.notify_one();
        }

    private:
        StoreLock& lock_;
        std::condition_variable wake_;
        bool stopped_ = false;
    };

    // The lock for one scope.
    class Hold {
    public:
        explicit Hold(StoreLock& lock) : turn_(lock) { turn_.wait(); }

    private:
        Turn turn_;
    };

private:
    std::mutex mutex_;
    std::deque<Turn*> turns_;
};

}  // namespace caliper_host
