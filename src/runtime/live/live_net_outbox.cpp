// Transfer the queue before the network thread dispatches its requests.
#include "runtime/live/live_net_outbox.h"

#include <utility>

namespace caliper_live {

uint32_t NetOutbox::next_request_id() {
    const uint32_t id = next_control_id_++;
    return id == 0 ? next_control_id_++ : id;
}

bool NetOutbox::push(Outgoing&& request) {
    std::lock_guard<std::mutex> g(out_mu_);
    if (outbox_.size() >= kMaxOutgoing) return false;
    outbox_.push_back(std::move(request));
    return true;
}

std::deque<Outgoing> NetOutbox::take() {
    std::deque<Outgoing> out;
    std::lock_guard<std::mutex> g(out_mu_);
    out.swap(outbox_);
    return out;
}

}  // namespace caliper_live
