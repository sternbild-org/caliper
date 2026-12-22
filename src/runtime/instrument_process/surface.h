// The sessions of instruments that run in a process of their own and share
// their surface with the renderer. Each renderer has one implementation.
#pragma once

#include "runtime/instrument_host/surface_session.h"

#include <functional>
#include <string>

namespace caliper_host {
class HostRenderer;
}

namespace caliper_surface {

using StopCommand = std::function<void(const std::string&)>;

// Give the result to InstrumentLoader::set_process_factory(). It is empty for
// a renderer with no shared surface, and the loader then runs its instruments
// in process. The renderer outlives the sessions, which draw with it.
Factory shared_surface_sessions(caliper_host::HostRenderer& renderer, std::function<bool()> overlay_open,
                                StopCommand stop_command);

}  // namespace caliper_surface
