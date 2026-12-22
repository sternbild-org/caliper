// Draw an open blueprint for Caliper Web and the native parity tools. The
// frame thread owns the runtime and page load. The result identifies the
// surface on screen, including the cover for a run that cannot continue.
#pragma once

#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/loading/workspace_loading.h"

namespace caliper_host {

enum class InstrumentDraw { instrument, loading_cover, terminal_cover };

// The caller binds LoadingRun for its own run before the draw.
InstrumentDraw draw_instrument(BlueprintRuntime& runtime, ProjectLoading& load, ImRect area,
                               const BlueprintLook& look, const std::optional<LoadSurface>& status,
                               const LoadFacts& facts, bool group_panel_loading);

}  // namespace caliper_host
