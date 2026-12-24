// Draw an open blueprint for Caliper Web and the native parity tools. The
// frame thread owns the runtime and page load. The result identifies the
// surface on screen, including the cover for a run that cannot continue.
#pragma once

#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/loading/workspace_loading.h"

#include <functional>

namespace caliper_host {

enum class InstrumentDraw { instrument, loading_cover, terminal_cover };

class ViewLoading;

// Both windows draw the run bar from the readout. The app also accepts input in
// the Builder canvas and records the load durations. The browser draws the runtime directly.
struct InstrumentWindow {
    const caliper_builder::RunReadout* readout = nullptr;
    const InstrumentGuide* guide = nullptr;
    const char* hint = nullptr;
    bool building = false;
    std::function<void(const ImRect&, const ViewLoading&)> content;
    std::function<void(bool)> finish;
};

// The caller binds LoadingRun for its own run before the draw.
InstrumentDraw draw_instrument(BlueprintRuntime& runtime, ProjectLoading& load, ImRect area,
                               const BlueprintLook& look, const std::optional<LoadSurface>& status,
                               const LoadFacts& facts, bool group_panel_loading, const InstrumentWindow& window = {});

}  // namespace caliper_host
