// Blueprint check results collect the findings and measurements for each fixture.
#include "runtime/blueprint_runtime/blueprint_check_result.h"

#include "core/blueprint/frame_diagnostics.h"
#include "protocol/caliper_codes.gen.h"
#include "protocol/net/sha1.h"
#include "runtime/blueprint_runtime/blueprint_source_diagnosis.h"
#include "runtime/interface_engine/ui_imgui.h"

#include <algorithm>
#include <utility>

namespace caliper_host {

namespace blueprint = caliper_builder::blueprint;

namespace {

bool describe_settle_warning(std::vector<BlueprintCheckLint>& lint, const char* kind, const std::string& id,
                             double frame_ms, double cap_ms) {
    for (auto& finding : lint) {
        if (finding.code != caliper_codes::kPieceUiLintSlowFrame) continue;
        finding.message = blueprint::slow_frame_warning(kind, id, "settle", frame_ms, cap_ms);
        finding.severity = "warning";
        return true;
    }
    return false;
}

void merge_guards(std::map<std::string, caliper_ui::UiGuardEntry>& dst,
                  const std::map<std::string, caliper_ui::UiGuardEntry>& src) {
    for (const auto& [key, usage] : src) {
        auto& peak = dst[key];
        if (usage.used > peak.used || usage.ratio > peak.ratio || peak.limit == 0) peak = usage;
    }
}

template <typename Item>
bool append_findings(BlueprintCheckResult& result, Item& item, const char* kind, const char* path) {
    const std::string label = std::string(kind) + " '" + item.id + "': ";
    const std::string where = path + item.id;
    for (const auto& text : item.clipped_text) {
        item.lint.push_back({caliper_codes::kPieceUiLintTextClipped, label + text + ".", where, 0, 0});
        push_unique_str(result.clipped_text, item.id + ": " + text);
    }
    for (const auto& text : item.overlapping_text) {
        item.lint.push_back({caliper_codes::kPieceUiLintTextOverlap, label + text + ".", where, 0, 0});
        push_unique_str(result.overlapping_text, item.id + ": " + text);
    }
    if (!item.runtime_error.empty()) push_unique_str(result.runtime_errors, item.id + ": " + item.runtime_error);
    const bool slow = describe_settle_warning(item.lint, kind, item.id, item.frame_ms, item.frame_ms_cap);
    result.lint.insert(result.lint.end(), item.lint.begin(), item.lint.end());
    return slow;
}

}  // namespace

void BlueprintCheckResult::fail(std::string reason) { error = std::move(reason); }

void BlueprintCheckResult::set_fixture(std::string_view name, int w, int h) {
    fixture = name;
    width = std::clamp(w, 320, 4096);
    height = std::clamp(h, 240, 4096);
}

void BlueprintCheckResult::include_primary(const BlueprintCheckResult& primary) {
    checks.push_back(primary);
}

void BlueprintCheckResult::merge(BlueprintCheckResult check, int w, int h) {
    if (!check.ok()) {
        error = check.error;
        return;
    }
    const auto prefix = check.fixture + " " + std::to_string(w) + "x" + std::to_string(h) + ": ";
    for (auto finding : check.lint) {
        finding.message = prefix + finding.message;
        lint.push_back(std::move(finding));
    }
    for (const auto& error : check.runtime_errors) runtime_errors.push_back(prefix + error);
    for (const auto& text : check.clipped_text) clipped_text.push_back(prefix + text);
    for (const auto& text : check.overlapping_text) overlapping_text.push_back(prefix + text);
    if (check.fixture == "live") {
        for (const auto& source : check.missing_sources) missing_sources.push_back(prefix + source);
        for (const auto& source : check.empty_sources) empty_sources.push_back(prefix + source);
        for (const auto& source : check.nan_values) nan_values.push_back(prefix + source);
        for (const auto& p : check.panels) {
            if (p.loading) push_unique_str(missing_sources, prefix + p.id + ": loading");
            if (p.partial_frame) push_unique_str(missing_sources, prefix + p.id + ": partial_frame");
        }
    }
    peak_heap_bytes = std::max(peak_heap_bytes, check.peak_heap_bytes);
    heap_growth_bytes = std::max(heap_growth_bytes, check.heap_growth_bytes);
    total_frame_ms = std::max(total_frame_ms, check.total_frame_ms);
    merge_guards(guard_usage, check.guard_usage);
    checks.push_back(std::move(check));
}

bool BlueprintCheckResult::add_panel(PanelCheckResult pr) {
    total_frame_ms += pr.frame_ms;
    peak_heap_bytes += pr.peak_heap_bytes;
    heap_growth_bytes += pr.heap_growth_bytes;
    for (const auto& [gk, gv] : pr.guard_usage) {
        auto it = guard_usage.find(gk);
        if (it == guard_usage.end() || gv.used > it->second.used || gv.ratio > it->second.ratio) {
            guard_usage[gk] = gv;
        }
    }
    for (const std::string& ms : pr.missing_sources) push_unique_str(missing_sources, pr.id + ": " + ms);
    for (const std::string& es : pr.empty_sources) push_unique_str(empty_sources, pr.id + ": " + es);
    for (const std::string& nv : pr.nan_sources) push_unique_str(nan_values, pr.id + ": " + nv);
    const bool slow = append_findings(*this, pr, "Panel", "panel.");
    panels.push_back(std::move(pr));
    return slow;
}

void BlueprintCheckResult::add_control(ControlCheckResult cr) {
    total_frame_ms += cr.frame_ms;
    append_findings(*this, cr, "Control", "control.");
    controls.push_back(std::move(cr));
}

void BlueprintCheckResult::record_control_guards(const std::map<std::string, caliper_ui::UiGuardEntry>& entries) {
    for (const auto& [key, usage] : entries) {
        auto& peak = guard_usage[key];
        if (usage.used >= peak.used) peak = usage;
    }
}

void BlueprintCheckResult::record_control_heap(std::uint64_t peak, std::size_t heap, std::optional<std::size_t> baseline) {
    peak_heap_bytes += peak;
    if (baseline) heap_growth_bytes += static_cast<std::int64_t>(heap) - static_cast<std::int64_t>(*baseline);
}

void BlueprintCheckResult::begin_replay(std::size_t steps) { replay.reserve(steps); }

void BlueprintCheckResult::record_heap_warning(const std::string& id) {
    const bool found = std::any_of(lint.begin(), lint.end(), [&](const auto& lint) {
        return lint.code == caliper_codes::kPieceUiLintHeapGrowth && lint.where == "panel." + id;
    });
    if (!found) lint.push_back({caliper_codes::kPieceUiLintHeapGrowth,
        "Post-GC heap increased across replay checkpoints beyond the 2 KiB allowance.",
        "panel." + id, 0, 0});
}

void BlueprintCheckResult::record_heap_growth(const std::string& id, std::int64_t growth) {
    for (auto& panel_res : panels) {
        if (panel_res.id != id || growth <= panel_res.heap_growth_bytes) continue;
        heap_growth_bytes += growth - panel_res.heap_growth_bytes;
        panel_res.heap_growth_bytes = growth;
    }
}

double BlueprintCheckResult::record_replay_panel(const std::string& id, const caliper_ui::UiPanelDrawOutput& output) {
    double frame_cap = caliper_ui::limits::kQualityFrameMs;
    merge_guards(guard_usage, output.guard_usage);
    for (auto& panel_res : panels) {
        if (panel_res.id != id) continue;
        if (output.loading) {
            panel_res.loading = true;
            panel_res.source_gate = output.source_gate;
            panel_res.shown_step = output.shown_step;
        }
        panel_res.partial_frame |= output.partial_frame;
        merge_guards(panel_res.guard_usage, output.guard_usage);
        const auto old_peak = panel_res.peak_heap_bytes;
        panel_res.peak_heap_bytes = std::max<std::uint64_t>(old_peak, output.peak_memory_bytes);
        peak_heap_bytes += panel_res.peak_heap_bytes - old_peak;
        panel_res.frame_ms = std::max(panel_res.frame_ms, output.frame_ms);
        frame_cap = std::min(frame_cap, panel_res.frame_ms_cap);
    }
    auto replay_finding = [&](const char* code, const std::string& message) {
        const auto where = "panel." + id;
        const bool exists = std::any_of(lint.begin(), lint.end(), [&](const auto& item) {
            return item.code == code && item.where == where && item.message == message;
        });
        if (!exists) lint.push_back({code, message, where, 0, 0});
    };
    for (const auto& text : output.clipped_text) {
        push_unique_str(clipped_text, id + ": " + text);
        replay_finding(caliper_codes::kPieceUiLintTextClipped, text);
    }
    for (const auto& text : output.overlapping_text) {
        push_unique_str(overlapping_text, id + ": " + text);
        replay_finding(caliper_codes::kPieceUiLintTextOverlap, text);
    }
    if (output.partial_frame) {
        lint.push_back(BlueprintCheckLint{caliper_codes::kBlueprintLintPartialFrame,
            "Gesture replay found an incomplete view frame.", "panel." + id, 0, 0});
        return frame_cap;
    }
    if (!output.error.ok()) {
        const std::string err_str = output.error.code + ": " + output.error.message;
        push_unique_str(runtime_errors, id + ": " + err_str);
        for (PanelCheckResult& panel_res : panels) {
            if (panel_res.id == id && panel_res.runtime_error.empty()) {
                panel_res.runtime_error = err_str;
            }
        }
    }
    return frame_cap;
}

void BlueprintCheckResult::record_slow_frame(const std::string& id, double worst_ms, double frame_cap) {
    BlueprintCheckLint warning{
        caliper_codes::kPieceUiLintSlowFrame,
        blueprint::slow_frame_warning("Panel", id, "replay", worst_ms, frame_cap),
        "panel." + id, 0, 0, "warning"};
    auto existing = std::find_if(lint.begin(), lint.end(), [&](const auto& item) {
        return item.code == warning.code && item.where == warning.where;
    });
    if (existing == lint.end()) lint.push_back(std::move(warning));
    else *existing = std::move(warning);
}

void BlueprintCheckResult::record_replay_frame(double frame_ms) {
    total_frame_ms = std::max(total_frame_ms, frame_ms);
}

void BlueprintCheckResult::broken_link(std::size_t step, const std::string& reason) {
    lint.push_back({caliper_codes::kBlueprintLintBrokenLink, reason, "replay[" + std::to_string(step) + "]", 0, 0});
}

void BlueprintCheckResult::add_step(GestureReplayStepResult step) { replay.push_back(std::move(step)); }

caliper_builder::CommandOutput blueprint_check_output(const BlueprintCheckResult& result) {
    if (!result.ok()) {
        return caliper_builder::CommandOutput::fail(
            caliper_builder::Error(caliper_codes::kPanelRenderFailed, result.error));
    }
    auto guard_usage_to_json = [](const std::map<std::string, caliper_ui::UiGuardEntry>& usage) {
        nlohmann::json obj = nlohmann::json::object();
        for (const auto& [k, v] : usage) {
            obj[k] = {{"used", v.used}, {"limit", v.limit}, {"ratio", v.ratio}};
        }
        return obj;
    };
    nlohmann::json checks = nlohmann::json::array();
    for (const auto& check : result.checks) {
        auto payload = blueprint_check_output(check).result;
        payload.erase("checks");
        payload.erase("guard_usage");
        for (auto& panel : payload["panels"]) {
            panel = {{"id", panel["id"]}, {"width", panel["width"]}, {"height", panel["height"]},
                     {"png_base64", panel["png_base64"]}};
        }
        checks.push_back(std::move(payload));
    }
    nlohmann::json panels = nlohmann::json::array();
    for (const PanelCheckResult& p : result.panels) {
        panels.push_back({
            {"id", p.id},
            {"primitive", p.primitive},
            {"width", p.width},
            {"height", p.height},
            {"png_base64", caliper_net::base64_encode(p.png.data(), p.png.size())},
            {"frame_ms", p.frame_ms},
            {"peak_heap_bytes", p.peak_heap_bytes},
            {"heap_growth_bytes", p.heap_growth_bytes},
            {"guard_usage", guard_usage_to_json(p.guard_usage)},
            {"runtime_error", p.runtime_error},
            {"sources_ready", p.source_gate.ready},
            {"sources_bound", p.source_gate.total},
            {"loading", p.loading},
            {"empty_state", p.empty_state},
            {"partial_frame", p.partial_frame},
            {"shown_step", p.shown_step ? nlohmann::json(*p.shown_step) : nlohmann::json(nullptr)},
            {"missing_sources", p.missing_sources},
            {"empty_sources", p.empty_sources},
            {"nan_sources", p.nan_sources},
            {"clipped_text", p.clipped_text},
            {"overlapping_text", p.overlapping_text},
        });
    }
    nlohmann::json replay = nlohmann::json::array();
    for (const GestureReplayStepResult& r : result.replay) {
        replay.push_back({
            {"step", r.step},
            {"op", r.op},
            {"png_base64", caliper_net::base64_encode(r.png.data(), r.png.size())},
            {"changed_panels", r.changed_panels},
            {"mutated_links", r.mutated_links},
            {"linked_changed", r.linked_changed},
            {"anim_settled", r.anim_settled},
        });
    }
    nlohmann::json lint = nlohmann::json::array();
    for (const BlueprintCheckLint& l : result.lint) {
        lint.push_back({
            {"severity", l.severity == "warning" ? "warning" : "error"},
            {"code", l.code},
            {"message", l.message},
            {"where", l.where},
            {"line", l.line},
            {"column", l.column},
        });
    }
    return caliper_builder::CommandOutput::ok({
        {"fixture", result.fixture},
        {"width", result.width},
        {"height", result.height},
        {"checks", std::move(checks)},
        {"total_frame_ms", result.total_frame_ms},
        {"peak_heap_bytes", result.peak_heap_bytes},
        {"heap_growth_bytes", result.heap_growth_bytes},
        {"guard_usage", guard_usage_to_json(result.guard_usage)},
        {"panels", std::move(panels)},
        {"replay", std::move(replay)},
        {"runtime_errors", result.runtime_errors},
        {"missing_sources", result.missing_sources},
        {"empty_sources", result.empty_sources},
        {"nan_values", result.nan_values},
        {"clipped_text", result.clipped_text},
        {"overlapping_text", result.overlapping_text},
        {"lint", std::move(lint)},
    });
}

}  // namespace caliper_host
