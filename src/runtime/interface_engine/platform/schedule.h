// Defines the live piece schedule and its frame clocks.
#pragma once

namespace caliper_ui {
// The tick and the slice deadline must use the same time base.
// Workers publish completed frames. Cooperative draws keep their inputs across ticks.
enum class LiveSchedule { Worker, Sliced };
extern const LiveSchedule live_schedule;
double frame_tick_ms();
double elapsed_ms();
bool fixed_clock_requested();

// Luau frontends share counters. Serialize analysis when the host has workers.
class AnalysisLock {
public:
    AnalysisLock();
    ~AnalysisLock();
    AnalysisLock(const AnalysisLock&) = delete;
    AnalysisLock& operator=(const AnalysisLock&) = delete;
};
}
