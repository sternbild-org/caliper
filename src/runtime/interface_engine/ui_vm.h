// Piece checks return diagnostics and can run on any thread.
// The frame thread or the live piece worker owns the VM and receives errors in the frame result.
#pragma once

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_frame.h"

#include <atomic>
#include <cstddef>
#include <map>
#include <memory>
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

// Returns true when `code` is a runaway guard refusal (memory or per-frame count limit).
bool is_ui_runaway_guard_code(std::string_view code);

class UiVm {
public:
    // Synchronous callers have no Stop control and retain the safepoint guard.
    UiVm();
    // A live owner keeps this latch alive until VM disposal. Stop is terminal.
    explicit UiVm(std::atomic_bool& stop);
    ~UiVm();
    UiVm(const UiVm&) = delete;
    UiVm& operator=(const UiVm&) = delete;

    bool load(std::string_view source, const UiFrameLimits& lim = {}, std::string_view piece = {});
    UiFrameResult frame(const UiFrameInput& input, UiBackend& backend);

    // Runs a full Luau GC cycle and returns current live VM heap bytes.
    std::size_t collect_garbage();
    // Runs a full Luau GC cycle and clears a latched runaway guard fault so the
    // host can retry drawing once. Returns false when the VM is unloaded or
    // faulted on a non-guard error.
    bool collect_garbage_and_recover();

    const UiDiagnostic& diagnostic() const;
    const UiFrameLimits& limits() const;
    bool ready() const;
    std::size_t loaded_source_bytes() const;
    std::size_t current_memory_bytes() const;
    std::size_t peak_memory_bytes() const;
    std::string last_canvas_hit(std::string_view canvas_id) const;
    bool has_active_gesture_capture() const;

    struct Impl;

private:
    void begin_frame(const UiFrameInput& input, UiBackend& backend);
#ifdef __EMSCRIPTEN__
    friend class UiPanelHost;
    void slice_until(double deadline_ms, double late_slice_ms);
    void begin_browser_slice();
    bool suspended() const;
    bool resume_module();
#endif
    std::unique_ptr<Impl> impl_;
};

}  // namespace caliper_ui
