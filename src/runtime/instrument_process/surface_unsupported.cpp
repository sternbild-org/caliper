// A renderer without shared surfaces can run instruments only in process.
// The empty factory keeps the loader on that path. This operation cannot fail.
#include "runtime/instrument_process/surface.h"

namespace caliper_surface {

Factory shared_surface_sessions(caliper_host::HostRenderer&, std::function<bool()>, StopCommand) { return {}; }

}  // namespace caliper_surface
