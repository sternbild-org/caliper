// The one request that the signal handler reaches, and the handler.
#include "app/shell/stop_request.h"

namespace caliper_host {

namespace {
// A signal handler gets no argument of ours, thus its request has static
// storage. It stays valid when a handler on another thread is late, and it
// stays made, because a process stops once.
StopRequest signal_request;
extern "C" void on_stop_signal(int) { signal_request.request(); }
}  // namespace

SignalStop::SignalStop(const std::vector<int>& signals) {
    for (const int signal : signals) previous_.push_back(caliper::platform::set_signal_handler(signal, on_stop_signal));
}

SignalStop::~SignalStop() {
    for (const auto& earlier : previous_) caliper::platform::restore_signal_action(earlier);
}

const StopRequest& SignalStop::request() const { return signal_request; }

}  // namespace caliper_host
