// The status bar marks step advances and reports the state of the run.

#include "runtime/ui/run_heartbeat.h"
#include "support/alive/time_units.h"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>

using namespace caliper_alive;
using namespace alive_test;

TEST_CASE("alive heartbeat: no pulse when attaching to paused or finished run, pulses only on real step advance") {
    HeartbeatTracker tracker;
    const std::int64_t t0 = 10 * kNsPerSec;

    // Attach to a paused run at step 50: pulse must remain 0.0f. A run that stands shows no rate.
    HeartbeatInput paused_in;
    paused_in.rate = 40.0;
    paused_in.run_state = "paused";
    paused_in.attached = true;
    paused_in.producer_alive = true;
    paused_in.has_step = true;
    paused_in.step = 50;
    paused_in.now_ns = t0;
    HeartbeatSnapshot snap = tracker.update(paused_in);
    CHECK(snap.run_state == "paused");
    CHECK(snap.has_step);
    CHECK(snap.step == 50);
    CHECK(snap.pulse == doctest::Approx(0.0f));
    CHECK_FALSE(snap.rate);
    CHECK(snap.summary_text == "paused \xC2\xB7 step 50");

    // Attach to a finished run: pulse stays 0.0f.
    HeartbeatInput finished_in = paused_in;
    finished_in.run_state = "finished";
    finished_in.step = 100;
    finished_in.now_ns = t0 + kNsPerSec;
    snap = tracker.update(finished_in);
    CHECK(snap.run_state == "finished");
    CHECK(snap.pulse == doctest::Approx(0.0f));

    // A script that goes without a close is not a finished run.
    HeartbeatInput lost_in = finished_in;
    lost_in.run_state = "lost";
    lost_in.producer_alive = false;
    snap = tracker.update(lost_in);
    CHECK(snap.run_state == "lost");
    CHECK(snap.summary_text.find("lost") == 0);

    // Reset and run with exact synthetic arrivals: 8 intervals over 200 ms.
    // Under Pure Data [bng] (250 ms hold, 50 ms break):
    //   0 ms: 1.0, 25 ms: 0.9, 50 ms: break (0.0), 75 ms: dark (0.0),
    // 100 ms: 1.0, 125 ms: 0.9, 150 ms: break (0.0), 175 ms: dark (0.0), 200 ms: 1.0.
    tracker.reset();
    std::int64_t t = 20 * kNsPerSec;
    for (int i = 0; i <= 8; ++i) {
        HeartbeatInput run_in;
        run_in.run_state = "running";
        run_in.attached = true;
        run_in.producer_alive = true;
        run_in.has_step = true;
        run_in.step = 100 + i;
        run_in.rate = 40.0;
        run_in.now_ns = t + i * 25 * kNsPerMs;
        snap = tracker.update(run_in);
        const int phase = i % 4;
        if (phase == 0) {
            CHECK(snap.pulse == doctest::Approx(1.0f));
        } else if (phase == 1) {
            CHECK(snap.pulse == doctest::Approx(0.9f));
        } else {
            CHECK(snap.pulse == doctest::Approx(0.0f));
        }
    }
    const std::int64_t t_last = t + 8 * 25 * kNsPerMs;
    CHECK(snap.run_state == "running");
    CHECK(snap.step == 108);
    CHECK(snap.summary_text == "running \xC2\xB7 step 108 \xC2\xB7 40.0 steps/s");

    // Decay cleanly over 250 ms without another step arrival.
    CHECK(tracker.pulse_intensity(t_last + HeartbeatTracker::kStepPulseHoldNs / 2) == doctest::Approx(0.5f));
    CHECK(tracker.pulse_intensity(t_last + HeartbeatTracker::kStepPulseHoldNs) == doctest::Approx(0.0f));
    CHECK(tracker.pulse_intensity(t_last + 5 * kNsPerSec) == doctest::Approx(0.0f));

    // Repeated poll at identical step does not re-trigger pulse.
    HeartbeatInput same_step;
    same_step.run_state = "running";
    same_step.attached = true;
    same_step.producer_alive = true;
    same_step.has_step = true;
    same_step.step = 108;
    same_step.rate = 40.0;
    same_step.now_ns = t_last + 2 * HeartbeatTracker::kStepPulseHoldNs;
    snap = tracker.update(same_step);
    CHECK(snap.pulse == doctest::Approx(0.0f));

    CHECK(snap.rate == 40.0);

    // Pause clears pulse and rate cleanly.
    HeartbeatInput pause_after = same_step;
    pause_after.run_state = "paused";
    pause_after.now_ns = t_last + 3 * HeartbeatTracker::kStepPulseHoldNs;
    snap = tracker.update(pause_after);
    CHECK(snap.pulse == doctest::Approx(0.0f));
    CHECK_FALSE(snap.rate);

    // The first step of a new run pulses, and its rate comes later.
    HeartbeatInput epoch2;
    epoch2.run_state = "running";
    epoch2.attached = true;
    epoch2.producer_alive = true;
    epoch2.has_step = true;
    epoch2.step = 1;
    epoch2.now_ns = t_last + 5 * kNsPerSec;
    snap = tracker.update(epoch2);
    CHECK(snap.pulse == doctest::Approx(1.0f));
    CHECK(snap.summary_text == "running \xC2\xB7 step 1");

    // Disconnected producer zeroes pulse.
    epoch2.producer_alive = false;
    epoch2.now_ns += 10 * kNsPerMs;
    snap = tracker.update(epoch2);
    CHECK(snap.run_state == "disconnected");
    CHECK(snap.pulse == doctest::Approx(0.0f));
}

TEST_CASE("alive heartbeat: Pure Data [bng] pulse at slow (2 steps/s) and fast (42 steps/s) rates plus launch state") {
    // Slow rate (2 steps/s = 500 ms interval): every step gets a full 250 ms decay with 250 ms dark rest.
    {
        HeartbeatTracker slow;
        const std::int64_t t0 = 100 * kNsPerSec;
        for (int s = 1; s <= 4; ++s) {
            const std::int64_t ts = t0 + static_cast<std::int64_t>(s - 1) * 500 * kNsPerMs;
            HeartbeatInput in;
            in.run_state = "running";
            in.attached = true;
            in.producer_alive = true;
            in.has_step = true;
            in.step = s;
            in.now_ns = ts;
            const HeartbeatSnapshot snap = slow.update(in);
            CHECK(snap.pulse == doctest::Approx(1.0f));
            CHECK(slow.pulse_intensity(ts + 125 * kNsPerMs) == doctest::Approx(0.5f));
            CHECK(slow.pulse_intensity(ts + 250 * kNsPerMs) == doctest::Approx(0.0f));
            CHECK(slow.pulse_intensity(ts + 450 * kNsPerMs) == doctest::Approx(0.0f));
        }
    }

    // Fast rate (42 steps/s ~= 23.81 ms interval): Pure Data [bng] breaks active flash after >= 50 ms
    // into a 50 ms dark break so the halo clearly blinks on real arrivals instead of staying stuck lit.
    {
        HeartbeatTracker fast;
        const std::int64_t t0 = 200 * kNsPerSec;
        const std::int64_t dt_ns = static_cast<std::int64_t>(std::llround(1.0e9 / 42.0));
        int lit_count = 0;
        int dark_count = 0;
        int fresh_peaks = 0;
        std::int64_t last_t = t0;
        for (int i = 0; i < 20; ++i) {
            last_t = t0 + static_cast<std::int64_t>(i) * dt_ns;
            HeartbeatInput in;
            in.run_state = "running";
            in.attached = true;
            in.producer_alive = true;
            in.has_step = true;
            in.step = i + 1;
            in.now_ns = last_t;
            const HeartbeatSnapshot snap = fast.update(in);
            if (snap.pulse > 0.0f) {
                ++lit_count;
                if (snap.pulse == doctest::Approx(1.0f)) ++fresh_peaks;
            } else {
                ++dark_count;
            }
        }
        CHECK(lit_count >= 9);
        CHECK(dark_count >= 6);
        CHECK(fresh_peaks >= 3);

        // Zero timers: once steps stop arriving, pulse finishes decaying and stays 0.0f indefinitely.
        CHECK(fast.pulse_intensity(last_t + HeartbeatTracker::kStepPulseHoldNs) == doctest::Approx(0.0f));
        CHECK(fast.pulse_intensity(last_t + 10 * kNsPerSec) == doctest::Approx(0.0f));
    }

    // Status bar during launch: says "starting" or "starting · <stage>", never "idle" or "disconnected".
    {
        HeartbeatTracker tracker;
        HeartbeatInput launch_in;
        launch_in.run_state = "none";
        launch_in.attached = false;
        launch_in.producer_alive = false;
        launch_in.launch_active = true;
        launch_in.launch_stage = "";
        launch_in.now_ns = 10 * kNsPerSec;

        HeartbeatSnapshot snap = tracker.update(launch_in);
        CHECK(snap.run_state == "starting");
        CHECK(snap.summary_text == "starting");
        CHECK(snap.pulse == doctest::Approx(0.0f));

        launch_in.launch_stage = "starting";
        snap = tracker.update(launch_in);
        CHECK(snap.run_state == "starting");
        CHECK(snap.summary_text == "starting");

        // Even if attached with producer not yet alive during launch, never "disconnected".
        launch_in.attached = true;
        launch_in.producer_alive = false;
        launch_in.launch_stage = "PyTorch import";
        snap = tracker.update(launch_in);
        CHECK(snap.run_state == "starting");
        CHECK(snap.summary_text == "starting \xC2\xB7 PyTorch import");

        // Explicit run_state == "starting" without launch_active also shows starting.
        HeartbeatInput explicit_starting;
        explicit_starting.run_state = "starting";
        explicit_starting.launch_stage = "MPS warm-up";
        explicit_starting.now_ns = 11 * kNsPerSec;
        snap = tracker.update(explicit_starting);
        CHECK(snap.run_state == "starting");
        CHECK(snap.summary_text == "starting \xC2\xB7 MPS warm-up");

        // Once the first active running step arrives, transitions cleanly to "running · step 1" with pulse.
        launch_in.run_state = "running";
        launch_in.attached = true;
        launch_in.producer_alive = true;
        launch_in.has_step = true;
        launch_in.step = 1;
        launch_in.now_ns = 12 * kNsPerSec;
        snap = tracker.update(launch_in);
        CHECK(snap.run_state == "running");
        CHECK(snap.has_step);
        CHECK(snap.step == 1);
        CHECK(snap.summary_text == "running \xC2\xB7 step 1");
        CHECK(snap.pulse == doctest::Approx(1.0f));
    }
}

TEST_CASE("alive heartbeat: allowlist rejects idle/unknown pulses, handles now_ns == 0 and INT64_MIN safely") {
    HeartbeatTracker tracker;

    // Real step arrival at now_ns == 0 must pulse cleanly and decay without relying on > 0 sentinel.
    HeartbeatInput zero_in;
    zero_in.run_state = "running";
    zero_in.attached = true;
    zero_in.producer_alive = true;
    zero_in.has_step = true;
    zero_in.step = 1;
    zero_in.now_ns = 0;
    HeartbeatSnapshot snap = tracker.update(zero_in);
    CHECK(snap.pulse == doctest::Approx(1.0f));
    CHECK(tracker.pulse_intensity(HeartbeatTracker::kStepPulseDecayNs / 2) == doctest::Approx(0.5f));
    CHECK(tracker.pulse_intensity(HeartbeatTracker::kStepPulseDecayNs) == doctest::Approx(0.0f));

    // Transitioning to "idle", "pausing", or unknown state clears prior active pulse immediately,
    // and step advances in those states never pulse.
    HeartbeatInput run_pulse = zero_in;
    run_pulse.step = 2;
    run_pulse.now_ns = 5 * kNsPerSec;
    CHECK(tracker.update(run_pulse).pulse == doctest::Approx(1.0f));

    // Re-arm running pulse before testing the next non-stepping state.
    for (const char* non_stepping : {"idle", "pausing", "warming_up", "unknown_state"}) {
        HeartbeatInput still_in = run_pulse;
        still_in.run_state = non_stepping;
        still_in.now_ns += 10 * kNsPerMs;
        snap = tracker.update(still_in);
        CHECK(snap.pulse == doctest::Approx(0.0f));
        CHECK(tracker.pulse_intensity(still_in.now_ns) == doctest::Approx(0.0f));

        // Even if a step advances while non-stepping, pulse remains 0.0f.
        still_in.step += 1;
        still_in.now_ns += 10 * kNsPerMs;
        snap = tracker.update(still_in);
        CHECK(snap.pulse == doctest::Approx(0.0f));

        // Re-arm running pulse before testing the next non-stepping state.
        run_pulse.step = still_in.step + 1;
        run_pulse.now_ns = still_in.now_ns + 10 * kNsPerMs;
        CHECK(tracker.update(run_pulse).pulse == doctest::Approx(1.0f));
    }

    // Extreme negative step/timestamp (INT64_MIN) followed by positive values must not overflow.
    tracker.reset();
    HeartbeatInput min_in;
    min_in.run_state = "running";
    min_in.attached = true;
    min_in.producer_alive = true;
    min_in.has_step = true;
    min_in.step = std::numeric_limits<std::int64_t>::min();
    min_in.now_ns = std::numeric_limits<std::int64_t>::min();
    snap = tracker.update(min_in);
    CHECK(snap.pulse == doctest::Approx(1.0f));

    HeartbeatInput pos_in = min_in;
    pos_in.step = 100;
    pos_in.now_ns = kNsPerSec;
    snap = tracker.update(pos_in);
    CHECK(snap.pulse == doctest::Approx(1.0f));
}
