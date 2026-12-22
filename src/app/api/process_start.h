#pragma once

#include <functional>
#include <optional>
#include <string>

namespace caliper_host {
class InstrumentLoader;
struct InstrumentEntry;
struct LaunchOutcome;

// The library file whose native code a launch of `entry` starts now. None for a
// blueprint, for the instrument that the page shows (`on_page`) while it runs,
// and for a status that launch_library() refuses. A process that still closes
// gives its library, because it can end at any time before the launch.
std::optional<std::string> started_library(const InstrumentEntry& entry, bool on_page);

LaunchOutcome launch_library(const InstrumentLoader& loader, int index, bool on_page,
                             const std::function<bool()>& open_page);
}
