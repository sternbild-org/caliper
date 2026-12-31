// `start_instrument` launches or restarts a library instrument.
// The app calls it on the frame thread. Each call owns its UI checkpoint.
// Outside a frame, the checkpoint is empty. If `start` returns false, the
// helper unwinds the UI to the checkpoint. It then calls `end_jobs` only
// if the loader retains a stale instance.
//
// In the app, `end_jobs` requests cancellation. Jobs can still use the
// instance after the helper returns. If `initialize()` returns false, the
// loader releases the instance once its jobs return. If `initialize()` throws
// a C++ exception, the loader also waits for a restart or close.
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
// opened, so nothing else ends that job: `end_jobs` requests its end here.
inline bool start_instrument(InstrumentLoader& loader, int idx, const std::function<bool()>& start,
                             const std::function<void()>& end_jobs) {
    const auto ui_checkpoint = UiCheckpoint::store();
    if (start()) return true;
    ui_checkpoint.recover();
    if (loader.at(idx).stale_instance) end_jobs();
    return false;
}

}  // namespace caliper_host
