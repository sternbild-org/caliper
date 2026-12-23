#pragma once

#include <functional>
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

LaunchOutcome launch_library(const InstrumentLoader& loader, int index, bool on_page,
                             const std::function<bool()>& open_page);
}
