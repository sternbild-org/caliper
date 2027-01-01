// Blueprint check results collect the findings and measurements for each fixture.
// The caller owns the result. On the caller's thread, merge stores each
// successful check by value and adds its lint findings to the summary.
// If the renderer fails for a check, merge copies its error instead.
#pragma once

#include "core/commands/registry.h"
#include "core/source_gate.h"
#include "runtime/interface_engine/ui_frame.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_ui { struct UiPanelDrawOutput; }

namespace caliper_host {

// A lint finding reported during offscreen checking.
struct BlueprintCheckLint {
    std::string code;
    std::string message;
    std::string where;
    int line = 0;
    int column = 0;
    std::string severity = "error";
};

// Offscreen check telemetry and PNG output for a single panel.
struct PanelCheckResult {
    caliper::SourceGate source_gate;
    bool loading = false;
    bool empty_state = false;
    bool partial_frame = false;
    std::optional<std::int64_t> shown_step;
    std::string id;
    std::string primitive;
    int width = 0;
    int height = 0;
    std::string png;  // encoded PNG bytes
    double frame_ms = 0.0;
    double frame_ms_cap = 16.0;
    std::uint64_t peak_heap_bytes = 0;
    std::int64_t heap_growth_bytes = 0;
    std::map<std::string, caliper_ui::UiGuardEntry> guard_usage;
    std::string runtime_error;
    std::vector<std::string> missing_sources;
    std::vector<std::string> empty_sources;
    std::vector<std::string> nan_sources;
    std::vector<std::string> clipped_text;
    std::vector<std::string> overlapping_text;
    bool blank_render = false;
    std::vector<BlueprintCheckLint> lint;
};

// Offscreen check telemetry for a single blueprint control.
struct ControlCheckResult {
    std::string id;
    std::string kind;
    int width = 0;
    int height = 0;
    double frame_ms = 0.0;
    double frame_ms_cap = 4.0;
    std::string runtime_error;
    std::vector<std::string> clipped_text;
    std::vector<std::string> overlapping_text;
    std::vector<BlueprintCheckLint> lint;
};

// Telemetry and full-frame PNG output for a single replayed gesture step.
struct GestureReplayStepResult {
    int step = 0;
    std::string op;
    std::string png;  // encoded PNG bytes
    std::vector<std::string> changed_panels;
    bool mutated_links = false;
    bool linked_changed = true;
    bool anim_settled = true;
};

// Offscreen check result across every panel and control of a blueprint.
struct BlueprintCheckResult {
    std::string fixture = "live";
    bool can_evaluate{};  // A window without a UI program cannot request an evaluation.
    int width = 0;
    int height = 0;
    std::vector<BlueprintCheckResult> checks;
    std::string error;  // non-empty when the offscreen renderer itself failed to start or draw
    double total_frame_ms = 0.0;
    std::uint64_t peak_heap_bytes = 0;
    std::int64_t heap_growth_bytes = 0;
    std::map<std::string, caliper_ui::UiGuardEntry> guard_usage;
    std::vector<PanelCheckResult> panels;
    std::vector<ControlCheckResult> controls;
    std::vector<GestureReplayStepResult> replay;
    std::vector<std::string> runtime_errors;
    std::vector<std::string> missing_sources;
    std::vector<std::string> empty_sources;
    std::vector<std::string> nan_values;
    std::vector<std::string> clipped_text;
    std::vector<std::string> overlapping_text;
    std::vector<BlueprintCheckLint> lint;
    bool ok() const { return error.empty(); }

    void fail(std::string reason);
    void set_fixture(std::string_view name, int w, int h);
    void include_primary(const BlueprintCheckResult& primary);
    void merge(BlueprintCheckResult check, int w, int h);
    // Return true if the panel has a slow frame at rest.
    bool add_panel(PanelCheckResult panel);
    void add_control(ControlCheckResult control);
    void record_control_guards(const std::map<std::string, caliper_ui::UiGuardEntry>& usage);
    void record_control_heap(std::uint64_t peak, std::size_t heap, std::optional<std::size_t> baseline);

    void begin_replay(std::size_t steps);
    void record_heap_warning(const std::string& id);
    void record_heap_growth(const std::string& id, std::int64_t growth);
    double record_replay_panel(const std::string& id, const caliper_ui::UiPanelDrawOutput& output);
    void record_slow_frame(const std::string& id, double worst_ms, double frame_cap);
    void record_replay_frame(double frame_ms);
    void broken_link(std::size_t step, const std::string& reason);
    void add_step(GestureReplayStepResult step);
};

// The host result payload for SessionHost::check_blueprint from a BlueprintCheckResult.
caliper_builder::CommandOutput blueprint_check_output(const BlueprintCheckResult& result);

}  // namespace caliper_host
