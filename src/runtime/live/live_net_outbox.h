// Pass outbound requests from the frame to the network thread in order.
// The source wakes the client and owns the socket and subscriptions.
#pragma once

#include "compute/live/live_source.h"
#include "protocol/base/thread_safety.h"
#include "protocol/net/json.h"
#include "protocol/net/wire.h"
#include "protocol/net/ws.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>

namespace caliper_live {

// The frame sends this message to the network thread. It keeps no reference.
struct Outgoing {
    enum class Kind { Control, Event, ViewRequest, Unsubscribe, Program } kind = Kind::Control;
    caliper_net::wire::Control control;
    uint64_t connection = 0;
    std::string eval_id, eval_view;
    std::weak_ptr<EvaluationControl> watch;
    // The queue and a pending evaluation can share the same encoded request.
    std::shared_ptr<const caliper_net::Bytes> encoded_control;
    caliper_net::wire::Program program;
    uint64_t key = 0;        // View for an event or view request
    std::string type;        // Event type
    caliper_net::Json body;  // Event detail or requested data view
};

// The mutex guards the queue. Controls and programs share one atomic sequence.
// Zero signals a failed request.
class NetOutbox {
public:
    uint32_t next_request_id();
    bool push(Outgoing&& request);
    std::deque<Outgoing> take();

private:
    static constexpr size_t kMaxOutgoing = 1024;   // queued for the network thread
    std::mutex out_mu_;
    std::deque<Outgoing> outbox_ CALIPER_GUARDED_BY(out_mu_);
    std::atomic<uint32_t> next_control_id_{1};
};

}  // namespace caliper_live
