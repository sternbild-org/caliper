#pragma once

#include "runtime/instrument_host/instrument_loader.h"
#include "runtime/ui/ui_recovery.h"
#include <functional>

namespace caliper_host {

// Starts entry `idx` from a page of the app. `start` is the loader's launch() or
// restart(). initialize() runs inside the frame of the page, after its windows
// have ended: checkpointed like frame(), in case it throws mid-UI.
//
// A throw from initialize() leaves the instance for a restart or for the close
// of the loader, and a job that initialize() started can still use it. No page
// opened, so nothing else ends that job: `join_workers` does so here.
inline bool start_instrument(InstrumentLoader& loader, int idx, const std::function<bool()>& start,
                             const std::function<void()>& join_workers) {
    const auto ui_checkpoint = UiCheckpoint::store();
    if (start()) return true;
    ui_checkpoint.recover();
    if (loader.at(idx).stale_instance) join_workers();
    return false;
}

}  // namespace caliper_host
