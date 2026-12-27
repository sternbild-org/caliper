#pragma once
// The owner of the calls that install a signal handler function. The product
// calls it in place of std::signal: a handler that the signal() of the
// ThreadSanitizer runtime installs on macOS can stop its thread without an end
// (docs/development/owners-and-ends.md, Signal Handlers).
//
// Threads: each function can run on any thread. A process has one action for
// each signal, thus the caller decides the order of two installations.
// The handler itself does only work that is safe in a signal handler.
#include <memory>

namespace caliper::platform {

// The complete action of one signal: its handler and, on POSIX, also its flags
// and its mask. Only the platform file knows the content.
struct SignalAction;

// Installs `handler` with the meaning of std::signal and returns the earlier
// action. Null when the system refuses the signal, which then keeps its action.
std::shared_ptr<const SignalAction> set_signal_handler(int signal, void (*handler)(int));
// Puts an earlier action back. Null changes nothing.
void restore_signal_action(const std::shared_ptr<const SignalAction>& earlier);

}  // namespace caliper::platform
