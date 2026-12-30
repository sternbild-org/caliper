// Provides native frame clocks and serializes Luau analysis.
// Native workers share a mutex for Luau analysis.
#include "runtime/interface_engine/platform/schedule.h"

#include <chrono>
#include <mutex>

namespace caliper_ui {
const LiveSchedule live_schedule = LiveSchedule::Worker;
namespace {
std::mutex analysis_mutex;
}

AnalysisLock::AnalysisLock() { analysis_mutex.lock(); }
AnalysisLock::~AnalysisLock() { analysis_mutex.unlock(); }
bool fixed_clock_requested() { return false; }
double elapsed_ms() {
    return std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
double frame_tick_ms() { return elapsed_ms(); }
}
