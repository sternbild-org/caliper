// A renderer without shared surfaces can run instruments only in process.
// The frame thread keeps the loader's local path. This operation cannot fail.
#include "runtime/instrument_host/surface_session.h"

namespace caliper_surface {

void configure(caliper_host::InstrumentLoader&, caliper_host::HostRenderer&,
               std::function<bool()>, StopCommand) {}

}  // namespace caliper_surface
