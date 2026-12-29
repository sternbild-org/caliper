// The piece checker returns Luau bytecode or a diagnostic without a draw.
// Each caller owns its result. Any thread can call the checker. AnalysisLock protects the frontend.
#pragma once

#include "core/blueprint/luau_checks.h"
#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_limits.h"

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_ui {

struct UiLintFinding {
    std::string code;      // caliper_codes::kPieceUiLint* constant
    std::string message;   // failure reason with source citation
    std::string source;    // published citation and/or doc anchor
    int line = 1;          // 1-based line number
    int column = 1;        // 1-based column number
};

using UiLinkReads = std::set<std::pair<UiLinkReadKind, std::string>>;

struct UiPieceAnalysis {
    std::vector<UiLintFinding> lint;
    // Dependencies used by uniquely named area callbacks, including captured locals.
    std::map<std::string, UiLinkReads> area_reads;

    // Summary signals for blueprint-level cross-checking.
    bool has_visual_output = false;
    bool has_geometric_view = false;       // canvas.begin, canvas.reserve, scene.begin, plot.begin, or ui.image
    bool has_custom_geometry = false;      // canvas.begin, canvas.reserve, scene.begin, or plot.drag_*
    bool has_continuous_gesture = false;   // direct continuous gesture or slider feeding local geometry
    bool has_continuous_ui_gesture = false;// host-owned canvas.drag, canvas.brush, or canvas.lasso gesture
    bool has_slider_control = false;       // ui.slider, ui.slider_int, or ui.range
    bool reads_cursor = false;             // cursor.get
    bool reads_picks = false;              // picks.selection, picks.hovered, or picks.version
    bool reads_any_hover = false;          // picks.hovered() or picks.version() with omitted/dynamic space
    bool reads_any_selection = false;      // picks.selection() or picks.version() with omitted/dynamic space
    std::size_t max_simultaneous_plots = 0;

    // State keys written by a slider/range control in this piece.
    std::vector<std::string> slider_written_states;
    // State keys read by this piece when it draws a geometric view.
    std::vector<std::string> state_keys_read_for_geometry;
    // All state keys read by this piece.
    std::vector<std::string> state_keys_read;
    std::vector<caliper_builder::LuauStateWrite> scoped_writes;
    // All blueprint source slots read via sources.* or source-bound view calls.
    std::vector<std::string> sources_read;
    // Key spaces referenced by keyed marks, source bindings, or picks.* calls.
    std::vector<std::string> key_spaces_used;
    // Key spaces of auto-highlighted marks (respond to both hover and selection).
    std::vector<std::string> highlight_key_spaces;
    // Explicit space/panel arguments passed to picks.hovered(...) or picks.version(...).
    std::vector<std::string> hover_spaces_read;
    // Explicit space/panel arguments passed to picks.selection(...) or picks.version(...).
    std::vector<std::string> selection_spaces_read;
};

struct UiCheckResult {
    UiDiagnostic diagnostic;
    std::string bytecode;
    std::vector<UiLintFinding> lint;
    UiPieceAnalysis analysis;

    bool ok() const { return diagnostic.ok(); }
};

// Runs static AST UI lint and interaction analysis on a ui.luau script. Thread-safe.
UiPieceAnalysis analyze_ui_piece(std::string_view source);

// Runs strict in-memory Luau static type checking against the built-in Caliper
// UI declarations (rejecting --!nocheck, --!nonstrict, require, and type
// function), then compiles to Luau bytecode on success. Thread-safe.
UiCheckResult check_and_compile_ui_piece(
    std::string_view source,
    std::size_t max_source_bytes = limits::kSourceBytesMax,
    std::string_view piece = {});

}  // namespace caliper_ui
