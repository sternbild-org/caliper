#pragma once
// A live source without a network and without a GPU: the test sets its controls and answers its requests.
#include "compute/live/live_source.h"
#include "protocol/net/sha1.h"

#include <doctest/doctest.h>

#include <atomic>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace live_net_test {

using caliper_net::Json;

struct EvaluationProbe final : caliper_live::EvaluationControl {
    std::atomic<bool> live{true};
    std::atomic<uint32_t> request{0};
    std::atomic<int> terminal{0};
    bool active() const override { return live; }
    bool can_issue(uint64_t) const override { return live && terminal == 0; }
    bool issue(uint64_t connection, uint32_t id, const std::function<bool()>& send) override {
        if (!can_issue(connection) || !send()) return false;
        request = id;
        return true;
    }
    void finish(bool success, const std::string&) override {
        int waiting = 0;
        terminal.compare_exchange_strong(waiting, success ? 1 : -1);
    }
};

// A Source whose 3.1 side the test scripts: what it allows, its CONTROLS, the
// replies it hands over, and every CONTROL it was asked to send (with the
// test's clock at the time).
class ScriptedSource : public caliper_live::Source {
public:
    caliper_live::ControlAccess access{true, ""};
    bool have = true;
    bool interpretation = true;
    bool alive = true;
    caliper_live::Controls ctl;
    std::vector<caliper_live::ControlReply> replies;
    struct Sent {
        std::string op, name;
        Json value;
        uint32_t id = 0;
        uint64_t at_ns = 0;
    };
    std::vector<Sent> sent;
    uint64_t clock_ns = 0;
    std::vector<caliper_live::LinkedSelection> sel;
    uint64_t sel_version = 0;
    std::string send_failure;
    uint64_t started = 0;
    std::string session = "scripted";

    std::string label() const override { return session; }
    std::string script() const override { return "train.py"; }
    uint64_t start_unix_ms() const override { return started; }
    int32_t producer_pid() const override { return 0; }
    bool producer_alive() override { return alive; }
    bool sync(std::vector<caliper_live::SourceView>*) override { return false; }
    bool take(uint64_t, uint64_t, caliper_live::Snapshot*) override { return false; }
    void release_prev(uint64_t) override {}
    void unclaim(uint64_t) override {}
    void drew(uint64_t, uint64_t, uint64_t) override {}
    uint64_t producer_dropped(uint64_t) override { return 0; }
    void heartbeat() override {}

    bool controls(caliper_live::Controls* out) override {
        if (!have) return false;
        *out = ctl;
        return true;
    }
    caliper_live::ControlAccess control_access() override { return access; }
    bool supports_interpretation() override { return interpretation; }
    bool occlusion = false;
    uint64_t connection = 0;
    std::shared_ptr<EvaluationProbe> evaluation = std::make_shared<EvaluationProbe>();
    uint64_t control_connection() const override { return connection; }
    bool supports_full_occlusion() override { return occlusion; }
    std::shared_ptr<caliper_live::EvaluationControl> evaluation_control(const std::string&, const std::string&) override {
        return evaluation;
    }
    uint32_t send_control(const std::string& op, const std::string& name, const Json& value, uint32_t,
                          std::string* error) override {
        if (!send_failure.empty()) {
            if (error) *error = send_failure;
            return 0;
        }
        sent.push_back({op, name, value, (uint32_t)sent.size() + 1, clock_ns});
        return (uint32_t)sent.size();
    }
    std::vector<caliper_live::ControlReply> take_control_replies() override {
        std::vector<caliper_live::ControlReply> out;
        out.swap(replies);
        return out;
    }
    uint64_t selections(std::vector<caliper_live::LinkedSelection>* out) override {
        *out = sel;
        return sel_version;
    }

    // A reply to request `id`, as it arrives after the current CONTROLS.
    void reply(uint32_t id, const char* status, Json value = Json(), const char* code = "", std::string message = "") {
        caliper_live::ControlReply r;
        r.request_id = id;
        r.op = sent.at(id - 1).op;
        r.name = sent.at(id - 1).name;
        r.status = status;
        r.value = value;
        r.message = std::move(message);
        if (*code) {
            r.error_code = code;
            r.error_message = "refused";
        }
        r.controls_version = ctl.version;
        replies.push_back(r);
    }
    // A new CONTROLS with lr's value and pending value.
    void controls_now(const char* state, double lr, Json pending = Json()) {
        ctl.run_state = state;
        ctl.params.resize(1);
        ctl.params[0].name = "lr";
        ctl.params[0].type = CALIPER_NET_PARAM_NUMBER;
        ctl.params[0].value = Json(lr);
        ctl.params[0].pending = pending;
        ctl.actions.resize(1);
        ctl.actions[0].name = "save";
        ++ctl.version;
    }
};

constexpr uint64_t kMs = 1000000ull;

// A run.eval of one float32 value: Draw's full form without a key, a scores request with `key` (empty: none).
inline Json eval_of(float value, const char* reply = nullptr, const char* key = "") {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, 4);
    const uint8_t raw[4] = {uint8_t(bits & 0xffu), uint8_t((bits >> 8) & 0xffu), uint8_t((bits >> 16) & 0xffu),
                            uint8_t((bits >> 24) & 0xffu)};
    Json params = Json::object();
    Json shape = Json::array();
    shape.push(1);
    Json chunks = Json::array();
    chunks.push(caliper_net::base64_encode(raw, 4));
    params.set("shape", shape);
    params.set("data_b64", chunks);
    if (reply) params.set("reply", reply);
    if (*key) params.set("key", key);
    return params;
}

inline Json full_request() {
    auto params = eval_of(0, "full", "stroke");
    Json shape = Json::array();
    for (int n : {1, 1, 2, 2}) shape.push(n);
    Json chunks = Json::array();
    chunks.push("AAAAAAAAAAAAAAAAAAAAAA==");
    Json expand = Json::object(), occlude = Json::object();
    occlude.set("size", 1);
    occlude.set("stride", 1);
    occlude.set("fill", -0.25);
    expand.set("occlude", occlude);
    params.set("shape", shape);
    params.set("data_b64", chunks);
    params.set("eval_id", "0123456789abcdef0123456789abcdef");
    params.set("expand", expand);
    return params;
}

inline uint32_t request_of(const Json& out) {
    REQUIRE_MESSAGE(!out.find("error"), out.dump());
    return static_cast<uint32_t>(out.find("request_id")->as_double());
}

inline void finish(ScriptedSource& source, uint32_t wire_id, double frame) {
    source.reply(wire_id, CALIPER_NET_STATUS_OK);
    source.replies.back().result = Json::object();
    source.replies.back().result.set("frame", frame);
}

}  // namespace live_net_test
