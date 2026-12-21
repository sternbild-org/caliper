// The isolated builder fixtures have no runtime. These checks refuse
// Luau sources and report the missing compiler to lint callers.
#include "core/blueprint/luau_checks.h"
#include "protocol/caliper_codes.gen.h"

namespace {
using namespace caliper_builder;

constexpr char reason[] = "This test host has no Luau compiler.";

programs::Verdict check_source(std::string_view, std::string_view) {
    return {caliper_codes::kProgramCompilerUnavailable, reason, "ui.luau"};
}

LuauAnalysis analyze(std::string_view) {
    LuauAnalysis result{};
    // A missing compiler has no source location.
    result.lint.push_back({caliper_codes::kProgramCompilerUnavailable, reason, 0, 0});
    return result;
}

const LuauChecks checks{check_source, analyze};
struct TestHost {
    TestHost() { register_luau_checks(checks); }
} host;
}  // namespace
