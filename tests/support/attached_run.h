#pragma once
// The run of an attached script, without a script process. `st` holds the values that the script sent last.
#include <core/session/run_control.h>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>

namespace caliper_test {

struct AttachedRun final : caliper_builder::RunControl {
    caliper_builder::RunState st;
    AttachedRun() { st.attached = true; }
    caliper_builder::RunState state() override { return st; }
    caliper_builder::Error set_param(const std::string&, const nlohmann::json&) override { return {}; }
    caliper_builder::Error run_action(const std::string&) override { return {}; }
    caliper_builder::Error pause(caliper_builder::RunPauseOp, std::int64_t) override { return {}; }
};

}  // namespace caliper_test
