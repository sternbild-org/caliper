// A handler function through sigaction, with the meaning of std::signal.
#include "core/platform/signal_handler.h"

#include <signal.h>

namespace caliper::platform {

struct SignalAction {
    int signal = 0;
    struct sigaction action {};
};

std::shared_ptr<const SignalAction> set_signal_handler(int signal, void (*handler)(int)) {
    struct sigaction action {};
    action.sa_handler = handler;
    // signal() of macOS and of glibc sets SA_RESTART (signal(3) of macOS, and signal(2) of Linux for
    // the BSD semantics of glibc). The mask of macOS is empty. The mask of glibc holds the signal
    // itself, which each system blocks during its handler without an entry too (sigaction(2)).
    action.sa_flags = SA_RESTART;
    sigemptyset(&action.sa_mask);
    auto earlier = std::make_shared<SignalAction>();
    earlier->signal = signal;
    if (sigaction(signal, &action, &earlier->action) != 0) return nullptr;
    return earlier;
}

void restore_signal_action(const std::shared_ptr<const SignalAction>& earlier) {
    if (earlier) sigaction(earlier->signal, &earlier->action, nullptr);
}

}  // namespace caliper::platform
