#pragma once
// The run in the status bar of each window: its state, its step and its rate, with a mark that pulses when a step arrives.
// The step and the rate come from their one owner (LoadingRun), and the tracker keeps only the time of the pulse.

#include <imgui_internal.h>

#include <cstdint>
#include <optional>
#include <string>

namespace caliper_alive {

// Named production app rule: Pure Data (Pd) [bng] flash/break timing
// (pure-data/src/g_all_guis.h & src/g_bang.c:
//  IEM_BNG_DEFAULTHOLDFLASHTIME = 250 ms,
//  IEM_BNG_DEFAULTBREAKFLASHTIME = 50 ms).
inline constexpr std::int64_t kStepPulseHoldNs = 250'000'000LL;
inline constexpr std::int64_t kStepPulseBreakNs = 50'000'000LL;
inline constexpr std::int64_t kStepPulseDecayNs = kStepPulseHoldNs;

struct HeartbeatInput {
    std::string run_state = "none";
    bool attached = false;
    bool producer_alive = false;
    bool has_step = false;
    std::int64_t step = 0;
    std::optional<double> rate;   // in steps per second
    std::int64_t now_ns = 0;
    bool launch_active = false;
    std::string launch_stage;
};

struct HeartbeatSnapshot {
    std::string run_state = "idle";
    bool has_step = false;
    std::int64_t step = 0;
    std::optional<double> rate;   // only for a run that steps
    float pulse = 0.0f;
    std::string summary_text;
};

class HeartbeatTracker {
public:
    static constexpr std::int64_t kStepPulseHoldNs = caliper_alive::kStepPulseHoldNs;
    static constexpr std::int64_t kStepPulseBreakNs = caliper_alive::kStepPulseBreakNs;
    static constexpr std::int64_t kStepPulseDecayNs = caliper_alive::kStepPulseHoldNs;

    HeartbeatSnapshot update(const HeartbeatInput& input);
    HeartbeatSnapshot snapshot(std::int64_t now_ns) const;
    float pulse_intensity(std::int64_t now_ns) const;
    void reset();

private:
    bool attached_ = false;
    bool producer_alive_ = false;
    std::string raw_state_ = "none";
    std::string display_state_ = "idle";
    std::string launch_stage_;
    bool has_last_step_ = false;
    std::int64_t last_step_ = 0;
    std::optional<double> rate_;
    bool pulse_active_ = false;
    std::int64_t last_pulse_ns_ = 0;
    bool has_break_ = false;
    std::int64_t break_until_ns_ = 0;
};

// The mark is a Sternbild live diamond: filled teal for a run that steps, with a thin outline only while the pulse goes
// down, outlined teal at the start of a run, and outlined in the secondary color for a run that stands. A press opens the
// launch log. A window without a log gives no `out_clicked`, and then the item takes no press.
ImRect draw_status_heartbeat(const HeartbeatSnapshot& snap,
                             bool* out_clicked = nullptr,
                             bool has_launch_log = false);
float status_heartbeat_width(const HeartbeatSnapshot& snap);

}  // namespace caliper_alive
