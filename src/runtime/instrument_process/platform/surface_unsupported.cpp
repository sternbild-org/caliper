#include "runtime/instrument_process/surface.h"

namespace caliper_surface {
// Without a shared surface transport the loader keeps instruments in the host process.
void configure(caliper_host::InstrumentLoader&, caliper_host::HostRenderer&,
               std::function<bool()>, StopCommand) {}
}
