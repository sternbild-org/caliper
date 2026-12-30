// Supplies clocks for UI budget measurements and live panel waits.
// Each thread owns its clock overrides.
#pragma once

#include <chrono>
#include <cstdlib>
#include <functional>
#include "runtime/interface_engine/platform/schedule.h"

namespace caliper_ui {

// This clock measures budget costs only: the watchdog, host draw time, and frame quality.
// Input, animation, and asynchronous progress use their own clocks in native and WebAssembly builds.
struct UiClock {
    using Clock = std::chrono::steady_clock;
    using Now = std::function<Clock::time_point()>;

    static Now& override_now() {
        static thread_local Now fn;
        return fn;
    }

    static Clock::time_point now() {
        if (auto& fn = override_now()) return fn();
        static const bool fixed = [] {
            if (fixed_clock_requested()) return true;
            const char* value = std::getenv("CALIPER_TEST_UI_CLOCK");
            return value && value[0] == '1';
        }();
        return fixed ? Clock::time_point{} : Clock::now();
    }
};

// Optional test-only virtual clock for UiLivePanel::draw's display-frame wait loop.
// Null by default in production and standard tests so UiClock::override_now() never
// interferes with live-panel wait deadlines.
struct UiLiveWaitClock {
    using Clock = std::chrono::steady_clock;

    std::function<Clock::time_point()> now;
    Clock::duration await_grace = std::chrono::seconds(5);
    std::function<bool(Clock::duration remaining_budget)> on_await;

    static UiLiveWaitClock*& current() {
        static thread_local UiLiveWaitClock* hook = nullptr;
        return hook;
    }
};

}  // namespace caliper_ui
