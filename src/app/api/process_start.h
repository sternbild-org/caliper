#pragma once

#include <functional>
#include <optional>

namespace caliper_host {
class InstrumentLoader;
struct LaunchOutcome;

// The page callback returns no result while the previous owner still has workers.
LaunchOutcome launch_library(const InstrumentLoader& loader, int index, bool on_page,
                             const std::function<std::optional<bool>()>& open_page);
}
