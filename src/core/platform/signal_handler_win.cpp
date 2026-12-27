// A handler function through std::signal, the one interface of the C runtime.
#include "core/platform/signal_handler.h"

#include <csignal>

namespace caliper::platform {

struct SignalAction {
    int signal = 0;
    void (*handler)(int) = nullptr;
};

std::shared_ptr<const SignalAction> set_signal_handler(int signal, void (*handler)(int)) {
    auto earlier = std::make_shared<SignalAction>();
    earlier->signal = signal;
    earlier->handler = std::signal(signal, handler);
    if (earlier->handler == SIG_ERR) return nullptr;
    return earlier;
}

void restore_signal_action(const std::shared_ptr<const SignalAction>& earlier) {
    if (earlier) std::signal(earlier->signal, earlier->handler);
}

}  // namespace caliper::platform
