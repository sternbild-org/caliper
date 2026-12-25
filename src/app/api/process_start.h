#pragma once

#include <functional>
#include <optional>
#include <string>

namespace caliper_host {
class InstrumentLoader;

// The launch response owns the JSON body on success or the refusal message
// and command code on failure. A normal launch answers HTTP 200.
struct LaunchOutcome {
    int status = 200;
    std::string body;
    std::string code;
};

struct InstrumentEntry;

// The library file whose native code a launch of `entry` starts now. None for a
// blueprint, for the instrument that the page shows (`on_page`) while it runs,
// and for a status that launch_library() refuses. A process that still closes
// gives its library, because it can end at any time before the launch.
std::optional<std::string> started_library(const InstrumentEntry& entry, bool on_page);

// The page callback returns no result while the previous owner still has workers.
LaunchOutcome launch_library(const InstrumentLoader& loader, int index, bool on_page,
                             const std::function<std::optional<bool>()>& open_page);
}
