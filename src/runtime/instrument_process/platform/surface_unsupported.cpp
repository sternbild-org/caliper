// Keeps instruments in the host process when shared surface transport is unavailable.
#include "runtime/instrument_host/surface_session.h"

namespace caliper_surface {
// Without a shared surface transport the loader keeps instruments in the host process.
void configure(caliper_host::InstrumentLoader&, caliper_host::HostRenderer&,
               std::function<bool()>, StopCommand) {}
}
