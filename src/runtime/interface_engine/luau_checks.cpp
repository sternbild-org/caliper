// Luau checks for native and browser hosts. Each call owns its compiler
// result. No VM state or borrowed data leaves a call.
#include "runtime/interface_engine/luau_checks.h"
#include "runtime/interface_engine/ui_piece_check.h"

#include <utility>

namespace caliper_ui {
namespace {

// Verdict reserves zero for an unknown source location.
std::uint32_t position(int value) {
    return value > 0 ? static_cast<std::uint32_t>(value) : 0u;
}

caliper_builder::programs::Verdict check_source(std::string_view source, std::string_view piece) {
    // The compiler reads the entire untrusted file. Use its source budget.
    const auto result = caliper_ui::check_and_compile_ui_piece(source, caliper_ui::limits::kSourceBytesMax, piece);
    if (result.ok()) return {};
    const auto& error = result.diagnostic;
    return {error.code, error.message, "ui.luau", position(error.line), position(error.column)};
}

caliper_builder::LuauAnalysis analyze(std::string_view source) {
    // Only the type check finds unknown keys. A source that it refuses keeps the findings of its syntax tree.
    auto typed = check_and_compile_ui_piece(source);
    auto result = typed.ok() ? std::move(typed.analysis) : analyze_ui_piece(source);
    caliper_builder::LuauAnalysis summary{
        {}, result.has_geometric_view,
        result.has_continuous_gesture || result.has_continuous_ui_gesture,
        result.reads_cursor, std::move(result.slider_written_states),
        std::move(result.state_keys_read_for_geometry), std::move(result.state_keys_read)};
    for (auto& f : result.lint)
        summary.lint.push_back({std::move(f.code), std::move(f.message), f.line, f.column});
    return summary;
}

}  // namespace

const caliper_builder::LuauChecks& luau_checks() {
    static const caliper_builder::LuauChecks checks{check_source, analyze};
    return checks;
}

}  // namespace caliper_ui
