// Decide which controls a viewer can submit and deliver their replies in receive order.
// The source owns the socket and the lock. A refusal leaves the request outside the queue.
#pragma once

#include "compute/live/live_source.h"
#include "protocol/net/json.h"
#include "protocol/net/wire.h"
#include "protocol/net/ws.h"
#include "runtime/live/live_net_outbox.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace caliper_live {

constexpr const char* kSessionRefusesControl = "the script does not let viewers control the run";

// The source mutex guards this entire value on the frame and network threads.
class NetControlExchange {
public:
    // The source lends the current capabilities for one call under its lock.
    struct Session {
        bool failed, connected, attached, ended;
        uint64_t connection;
        bool server_occlusion;
        const std::vector<std::string>& caps;

        bool full_occlusion_locked() const;
    };

    // The receiver keeps the watch alive through the callback after unlock.
    struct Completion {
        std::shared_ptr<EvaluationControl> watch;
        bool success = false;
        std::string message;
    };

    static Controls parse_controls(const caliper_net::wire::Controls& c);

    // Frame thread. Reserve or track before enqueue and undo only a failed enqueue.
    bool controls(Controls* out) const;
    ControlAccess access_locked(const Session& session) const;
    bool authorize(const Session& session, const std::string& op, const std::string& name,
                   const caliper_net::Json& value, Outgoing& o, bool& evaluation, std::string* err) const;
    bool reserve(const Session& session, const Outgoing& o, std::string* err);
    void cancel_reservation(uint32_t id) { reservations_.erase(id); }
    void track(const Outgoing& o);
    void cancel_evaluation(uint32_t id) { evaluations_.erase(id); }
    std::vector<ControlReply> take_control_replies();
    bool viewer_allowed() const { return welcome_control_; }
    bool script_refuses() const { return controls_.refuses_control; }

    // Network thread. A watched terminal holds its reservation until the frame drains it.
    void set_available(bool available) { server_controls_ = available; }
    void welcome(const caliper_net::wire::Welcome& w);
    void publish(Controls&& parsed);
    Completion receive(ControlReply&& r, uint64_t connection);
    void unfinished(uint64_t connection, std::vector<uint32_t>& ids) const;
    bool has_evaluations() const { return !evaluations_.empty(); }
    bool pending(uint32_t id) const { return evaluations_.count(id) != 0; }
    void resume(uint64_t connection, std::deque<Outgoing>& out);
    void clear_evaluations() { evaluations_.clear(); }
    void forget_controls();

private:
    struct Evaluation {
        uint64_t connection;
        caliper_net::SharedBytes bytes;
    };
    struct Reservation {
        uint64_t connection;
        std::string id;
        std::weak_ptr<EvaluationControl> watch;
        bool terminal = false;
    };

    static constexpr size_t kMaxReplies = 256;     // CONTROL_REPLYs the frame thread has not read

    bool server_controls_ = false, welcome_control_ = false;
    bool have_controls_ = false, controls_points_fresh_ = false;
    Controls controls_;
    std::map<uint32_t, Evaluation> evaluations_;
    std::map<uint32_t, Reservation> reservations_;
    size_t terminal_count_ = 0;
    std::deque<ControlReply> replies_;
};

}  // namespace caliper_live
