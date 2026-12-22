// The one request that the signal handler reaches, and the handler.
#include "app/shell/stop_request.h"

#include <csignal>

namespace caliper_host {

namespace {
// A signal handler gets no argument of ours, thus its request has static
// storage. It stays valid when a handler on another thread is late, and it
// stays made, because a process stops once.
StopRequest signal_request;
extern "C" void on_stop_signal(int) { signal_request.request(); }
}  // namespace

SignalStop::SignalStop(const std::vector<int>& signals) {
    for (const int signal : signals) previous_.emplace_back(signal, std::signal(signal, on_stop_signal));
}

SignalStop::~SignalStop() {
    for (const auto& [signal, handler] : previous_) std::signal(signal, handler);
}

const StopRequest& SignalStop::request() const { return signal_request; }

}  // namespace caliper_host
