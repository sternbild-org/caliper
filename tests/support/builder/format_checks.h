// The headless core fixtures supply valid Luau text. They test the format
// around it. These stateless callbacks return owned results on any thread.
#pragma once

#include "core/blueprint/luau_checks.h"

namespace caliper_test {
inline caliper_builder::programs::Verdict valid_source(std::string_view, std::string_view) { return {}; }
inline caliper_builder::LuauAnalysis no_findings(std::string_view) { return {}; }

inline constexpr caliper_builder::LuauChecks format_checks{valid_source, no_findings};
}  // namespace caliper_test
