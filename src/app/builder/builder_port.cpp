// A port without a session revision requests a fresh read on each call.
#include "app/builder/builder_port.h"

namespace caliper_host {

uint64_t BuilderPort::version() const { return ++calls_; }

}  // namespace caliper_host
