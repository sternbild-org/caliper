#pragma once
// JobControl coordinates cancellation and commit for a command job.
// A command worker checks cancellation between operations. A running
// library call can install an interrupt while its resource is alive.
// The mutex orders cancellation, release of the interrupt and commit.
#include "core/platform/process_control.h"

#include <functional>
#include <mutex>
#include <utility>

namespace caliper_builder {

class JobControl : public acp::ProcessControl {
public:
    bool cancel() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (committed_) return false;
        cancelled_ = true;
        if (interrupt_) interrupt_();
        return true;
    }

    bool cancelled() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        return cancelled_;
    }

    // After publication the worker must report the real outcome. A late
    // cancellation cannot promise that a file or transaction did not change.
    bool commit() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (cancelled_) return false;
        committed_ = true;
        return true;
    }

    void interrupt_with(std::function<void()> fn) override {
        std::lock_guard<std::mutex> lock(mutex_);
        interrupt_ = std::move(fn);
        if (cancelled_ && interrupt_) interrupt_();
    }

private:
    mutable std::mutex mutex_;
    bool cancelled_ = false;
    bool committed_ = false;
    std::function<void()> interrupt_;
};

}  // namespace caliper_builder
