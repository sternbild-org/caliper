// A fake attached run for AppSession tests. Each case owns its link.
#pragma once

#include "compute/live/live_source.h"
#include "protocol/net/json.h"
#include "runtime/live/live_attach.h"

#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

namespace caliper_test {

// The attached script's run, faked: its CONTROLS, its access, what each
// request answers, and what was sent. The frame thread and the test's thread
// both read it, so it has a lock.
struct FakeLink final : caliper_live::RunLink {
    mutable std::mutex m;
    bool is_attached = true;
    std::string name = "train.py";
    caliper_live::ControlAccess acc{true, ""};
    bool have = true;
    caliper_live::Controls ctl;
    std::string refuse;   // what a request answers; "" sends it
    struct Sent {
        std::string op, name, value;
        uint32_t count = 0;
    };
    std::vector<Sent> sent;
    std::map<std::string, ActionResult> results;
    std::map<std::string, std::string> param_errors;
    std::string session = "first";
    std::string param_error(const std::string& name) const override;
    std::string control_session() const override { return session; }
    // The refusals that the run bar shows: op, name, why and whether the script is the same.
    std::vector<std::tuple<std::string, std::string, std::string, bool>> shown;
    std::condition_variable shown_changed;
    void show_refusal(const std::string& op, const std::string& n, const std::string& why, bool same_run) override;
    std::tuple<std::string, std::string, std::string, bool> next_refusal();

    FakeLink();
    bool attached() const override;
    std::string script() const override;
    const caliper_live::Controls* controls() const override;
    caliper_live::ControlAccess access() const override;
    std::string send(const std::string& op, const std::string& n, const caliper_net::Json& value,
                     uint32_t count) override;
    ActionResult action_result(const std::string& n) const override;
};

}  // namespace caliper_test
