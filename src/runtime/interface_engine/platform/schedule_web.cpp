#include "runtime/interface_engine/platform/schedule.h"

#include <emscripten.h>

namespace caliper_ui {
const LiveSchedule live_schedule = LiveSchedule::Sliced;
// All slices run on the document thread.
AnalysisLock::AnalysisLock() = default;
AnalysisLock::~AnalysisLock() = default;
bool fixed_clock_requested() {
    // The page sets this property outside the module. Quote its name to keep Closure from renaming it.
    return EM_ASM_INT({ return globalThis["__caliperTestUiClock"] === true; });
}
double elapsed_ms() { return emscripten_get_now(); }
double frame_tick_ms() {
    // The document timeline retains the tick even if an earlier callback ran late.
    return EM_ASM_DOUBLE({
        var stamp = document.timeline && document.timeline.currentTime;
        return typeof stamp === "number" ? stamp : performance.now();
    });
}
}
