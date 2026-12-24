#include "agent/sidecar/platform/hardware.h"

namespace caliper_builder::agent {
// The conformance report has no Linux hardware probe.
std::string hardware() { return "unknown"; }
}
