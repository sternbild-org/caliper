// A session without a VM checks frame times from the host. The table is
// immutable and each call returns its own diagnostic.
#include "core/session/luau_checks.h"
#include "core/session/ui_frame_diagnostics.h"
#include "compute/programs/piece.h"

namespace caliper_builder {

const LuauChecks luau_checks{
    nullptr,  // Source analysis requires the runtime compiler.
    blueprint::piece_limits::kFrameMsMax,  // One display interval per piece_ui_frame_ms_max.
    [](const std::string& panel, double frame_ms, double cap_ms) {
        return caliper_ui::slow_frame_warning("Panel", panel, "host-reported", frame_ms, cap_ms);
    }};

}  // namespace caliper_builder
