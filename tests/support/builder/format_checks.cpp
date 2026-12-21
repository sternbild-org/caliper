// The isolated builder tests supply valid Luau sources. This fixture
// lets them check the enclosing format without a runtime dependency.
// Only the runtime suite can check source diagnostics.
#include "core/blueprint/luau_checks.h"

#include <cstdio>

namespace {
using namespace caliper_builder;

programs::Verdict valid_source(std::string_view, std::string_view) { return {}; }
LuauAnalysis no_findings(std::string_view) { return {}; }

struct TestHost {
    TestHost() {
        std::fputs("Isolated builder fixture: format checks only. No Luau compiler or lint.\n", stderr);
        static const LuauChecks checks{valid_source, no_findings};
        register_luau_checks(checks);
    }
} host;
}  // namespace
