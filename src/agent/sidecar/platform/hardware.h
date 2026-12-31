// hardware() describes the local computer for the conformance report.
// The caller owns the returned string and decides which reports include it.
// The function runs on the caller's thread and keeps no state between calls.
// On macOS, it reports the CPU brand and the RAM size in whole GiB.
// It labels the size "GB" and uses zero if the size is unavailable.
// On Linux, it returns "unknown".
#pragma once

#include <string>

namespace caliper_builder::agent {
std::string hardware();
}
