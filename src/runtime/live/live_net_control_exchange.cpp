// Keep request admission, replay and terminal delivery under the source lock.
#include "runtime/live/live_net_control_exchange.h"

#include "caliper/live_net.h"
#include "runtime/live/live_net_control_decode.h"
#include "runtime/live/live_net_source_internal.h"

#include <algorithm>
#include <utility>

namespace caliper_live {

namespace wire = caliper_net::wire;
using caliper_net::Json;

bool NetControlExchange::Session::full_occlusion_locked() const {
    return connection && connected && attached && !ended && server_occlusion &&
           has_cap(caps, CALIPER_NET_CAP_INTERPRETATION) &&
           has_cap(caps, CALIPER_NET_CAP_EVAL_FULL_OCCLUDE);
}

// CONTROLS as the frame thread reads it (wire protocol 3.1, "controls").
Controls NetControlExchange::parse_controls(const wire::Controls& c) {
    Controls out = decode_control_values(c);
    out.refuses_control = !c.control.value_or(true);
    return out;
}

bool NetControlExchange::controls(Controls* out) const {
    if (!have_controls_) return false;
    *out = controls_;
    return true;
}

// Who may control (wire protocol 3.1, "Who may control").
ControlAccess NetControlExchange::access_locked(const Session& session) const {
    if (session.failed || !session.connected || !session.attached) return {false, "not attached to a session"};
    if (session.ended) return {false, "the session has ended"};
    if (!server_controls_) return {false, "the server takes no controls (Caliper Net wire protocol 3.0)"};
    if (!welcome_control_)
        return {false, "the server does not let this viewer control (a hub needs --allow-control)"};
    if (!has_cap(session.caps, CALIPER_NET_CAP_CONTROLS)) return {false, "the script takes no controls"};
    if (controls_.refuses_control) return {false, kSessionRefusesControl};
    return {true, ""};
}

bool NetControlExchange::authorize(const Session& session, const std::string& op, const std::string& name,
                                   const Json& value, Outgoing& o, bool& evaluation, std::string* err) const {
    const ControlAccess a = access_locked(session);
    const Json* method = op == CALIPER_NET_OP_INTERPRET ? value.find("method") : nullptr;
    o.connection = session.connection;
    const auto* params = method && method->as_string() == "run.eval" ? value.find("params") : nullptr;
    evaluation = params != nullptr;
    if (params && full_occlusion(*params)) {
        const auto* id = params->find("eval_id");
        const auto* key = params->find("key");
        if (!session.full_occlusion_locked() || !id || id->as_string().empty() || !key || !key->is_string()) {
            if (err) *err = kUnsupportedOcclusion;
            return false;
        }
        o.eval_id = id->as_string();
    }
    const bool read = method && method->is_string() &&
        (method->as_string().rfind("feature.", 0) == 0 ||
         method->as_string() == "trace.read" || method->as_string() == "trace.status" ||
         method->as_string() == "run.eval");
    if (op == CALIPER_NET_OP_INTERPRET && !has_cap(session.caps, CALIPER_NET_CAP_INTERPRETATION)) {
        if (err) *err = "The script did not announce interpretation.";
        return false;
    }
    if (op == CALIPER_NET_OP_SET && !has_cap(session.caps, CALIPER_NET_CAP_TEXT_PARAMS)) {
        const bool text_parameter = std::any_of(controls_.params.begin(), controls_.params.end(),
            [&](const ControlParam& p) { return p.name == name && p.type == CALIPER_NET_PARAM_TEXT; });
        if (text_parameter || (value.is_string() &&
            (value.as_string().empty() || value.as_string().size() > CALIPER_NET_NAME_MAX))) {
            if (err) *err = "The script did not announce text_params.";
            return false;
        }
    }
    if ((!a.allowed && !read) || session.failed || !session.connected || !session.attached || session.ended) {
        if (err) *err = a.why;
        return false;
    }
    return true;
}

bool NetControlExchange::reserve(const Session& session, const Outgoing& o, std::string* err) {
    if (o.connection != session.connection || !session.full_occlusion_locked() ||
        reservations_.size() >= kMaxInterpretations) {
        if (err) *err = !session.full_occlusion_locked() ? kUnsupportedOcclusion : "The evaluation cannot be sent.";
        return false;
    }
    reservations_.emplace(o.control.request_id, Reservation{o.connection, o.eval_id, o.watch});
    return true;
}

void NetControlExchange::track(const Outgoing& o) {
    evaluations_.emplace(o.control.request_id, Evaluation{o.connection, o.encoded_control});
}

std::vector<ControlReply> NetControlExchange::take_control_replies() {
    std::vector<ControlReply> out(replies_.begin(), replies_.end());
    for (const auto& r : out)
        if (r.reserved) reservations_.erase(r.request_id);
    terminal_count_ = 0;
    replies_.clear();
    return out;
}

void NetControlExchange::welcome(const wire::Welcome& w) {
    controls_points_fresh_ = true;   // a new connection must not inherit pre-disconnect points
    welcome_control_ = w.control.value_or(false);
}

void NetControlExchange::publish(Controls&& parsed) {
    if (parsed.interventions.is_object() && parsed.interventions.find("points") == nullptr) {
        const Json* prev = (!controls_points_fresh_ && controls_.interventions.is_object())
                               ? controls_.interventions.find("points")
                               : nullptr;
        parsed.interventions.set("points", (prev && prev->is_array()) ? *prev : Json::array());
    }
    controls_points_fresh_ = false;
    parsed.version = controls_.version + 1;
    controls_ = std::move(parsed);
    have_controls_ = true;
}

NetControlExchange::Completion NetControlExchange::receive(ControlReply&& r, uint64_t connection) {
    Completion completion;
    if (!r.connection) r.connection = connection;
    r.controls_version = controls_.version;
    if (const auto eval = evaluations_.find(r.request_id); eval != evaluations_.end()) {
        if (r.connection != eval->second.connection) return {};
        if (r.status != CALIPER_NET_STATUS_QUEUED) evaluations_.erase(eval);
    } else if (!r.request_id && r.op == CALIPER_NET_OP_INTERPRET && r.status == CALIPER_NET_STATUS_ERROR) {
        evaluations_.clear();
    }
    const auto it = reservations_.find(r.request_id);
    if (it != reservations_.end()) {
        auto& slot = it->second;
        if (slot.connection != r.connection || slot.terminal) return {};
        const auto* id = r.result.find("eval_id");
        if ((!r.op.empty() && r.op != CALIPER_NET_OP_INTERPRET) ||
            (r.status == CALIPER_NET_STATUS_OK && (!id || id->as_string() != slot.id))) {
            r.op = CALIPER_NET_OP_INTERPRET;
            r.status = CALIPER_NET_STATUS_ERROR;
            r.error_code = CALIPER_NET_ERR_BAD_REQUEST;
            r.error_message = "The control reply does not match the evaluation.";
        }
        if (r.status != CALIPER_NET_STATUS_QUEUED) {
            r.reserved = slot.terminal = true;
            ++terminal_count_;
            completion.watch = slot.watch.lock();
            completion.success = r.status == CALIPER_NET_STATUS_OK;
            completion.message = r.error_message;
        }
    }
    // Preserve receive order. Only ordinary traffic competes for
    // kMaxReplies. A watched terminal owns its reserved entry.
    if (!r.reserved && replies_.size() >= kMaxReplies + terminal_count_) {
        const auto oldest = std::find_if(replies_.begin(), replies_.end(),
                                         [](const auto& item) { return !item.reserved; });
        replies_.erase(oldest);
    }
    replies_.push_back(std::move(r));
    return completion;
}

void NetControlExchange::unfinished(uint64_t connection, std::vector<uint32_t>& ids) const {
    for (const auto& item : reservations_)
        if (item.second.connection == connection && !item.second.terminal) ids.push_back(item.first);
}

void NetControlExchange::resume(uint64_t connection, std::deque<Outgoing>& out) {
    // Each new socket gets each unanswered evaluation once, ahead of
    // later controls. The same wire ID still names its reply.
    for (auto it = evaluations_.rbegin(); it != evaluations_.rend(); ++it) {
        auto& eval = it->second;
        if (eval.connection == connection) continue;
        eval.connection = connection;
        auto& next = out.emplace_front();
        next.connection = connection;
        next.control.request_id = it->first;
        next.control.op = CALIPER_NET_OP_INTERPRET;
        next.encoded_control = eval.bytes;
    }
}

void NetControlExchange::forget_controls() {
    have_controls_ = false;
    const uint64_t version = controls_.version + 1;
    controls_ = Controls{};
    controls_.version = version;
}

}  // namespace caliper_live
