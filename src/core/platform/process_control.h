// ProcessControl lets the process runner check for cancellation and register
// a callback that interrupts waits for pipe activity or child exit.
// A child process borrows cancellation and wakeup from its caller.
#pragma once

#include <functional>

namespace caliper_builder::acp {

class ProcessControl {
public:
    virtual bool cancelled() const = 0;

    // An empty callback removes the interrupt before the caller releases the pipe.
    virtual void interrupt_with(std::function<void()> fn) = 0;

protected:
    ~ProcessControl() = default;
};

}  // namespace caliper_builder::acp
