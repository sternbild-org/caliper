#pragma once
// ControlGate: one viewer control between the stream hub and the command path
// of an app that embeds the hub (HubOptions::on_control).
//
// The hub holds the packet, because only its thread can use the connection of
// the producer. The command layer decides whether the packet goes out, because
// each change of a run is a command. The gate joins the two decisions: the
// command claims the route before it succeeds, and a route that a command
// claimed cannot end before the hub sends its packet. Thus the packet of each
// journaled success goes to the connection of the producer, and a control whose
// viewer left, or whose wait ended, makes the command fail instead. Only the
// end of that connection itself can still lose a packet, as it can lose one that
// is already on its way.
//
//   held      the hub waits for the command, and the route can still end
//   claimed   the command runs and the route is its own
//   released  the command succeeded and is in the journal: the hub sends
//   refused   the command ended with an error, which the viewer receives
//   retired   the route ended first, and claim() fails
#include <functional>
#include <mutex>
#include <string>
#include <utility>

namespace caliper_net {

class ControlGate {
public:
    enum class State { held, claimed, released, refused, retired };

    // `run_state` is the state that the producer reported last. `wake` makes the hub look at the gate. It
    // is never called after retire() or close(), thus the gate can outlive the hub.
    ControlGate(std::string run_state, std::function<void()> wake)
        : run_state_(std::move(run_state)), wake_(std::move(wake)) {}

    const std::string& run_state() const { return run_state_; }

    // ---- the command path, on any thread ----

    // The last step of the command. False when the route ended before.
    bool claim() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_ != State::held) return false;
        state_ = State::claimed;
        return true;
    }
    // The end of the command, after its journal entry. An empty `why` is a success.
    void finish(const std::string& why) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_ != State::held && state_ != State::claimed) return;
        const bool sent = state_ == State::claimed && why.empty();
        state_ = sent ? State::released : State::refused;
        if (!sent) why_ = why.empty() ? "The command ended before it took the control." : why;
        wake_();
    }

    // ---- the hub's thread ----

    State state() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return state_;
    }
    std::string why() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return why_;
    }
    // Ends a route that still waits for its command. False when the command has it already.
    bool retire() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_ == State::claimed || state_ == State::released) return false;
        state_ = State::retired;
        return true;
    }
    // The connection of the producer is gone, thus no packet can go out.
    void close() {
        std::lock_guard<std::mutex> lock(mutex_);
        state_ = State::retired;
    }

private:
    const std::string run_state_;
    const std::function<void()> wake_;
    mutable std::mutex mutex_;
    State state_ = State::held;
    std::string why_;
};

}  // namespace caliper_net
