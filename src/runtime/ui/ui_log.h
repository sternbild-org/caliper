// UI recovery and the script drivers use the same prefix on standard error.
// The prefix is immutable and needs no thread synchronization.
#pragma once

namespace caliper_host {

inline constexpr char kUiLogPrefix[] = "[ui] ";

}  // namespace caliper_host
