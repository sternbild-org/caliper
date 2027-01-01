#pragma once

#include <core/load_stage.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace caliper {

enum class SourceState { ready, pending, unavailable };

struct BoundSource {
    std::string source;
    std::string slot;
    SourceState state = SourceState::ready;
    std::optional<std::int64_t> step;
    bool on_demand = false;
    // The source keeps no history (history 0): it has no older copy to show at a held cursor, so
    // its newest copy is in range at any cursor (rule G1).
    bool no_history = false;
    std::string evaluation_id;
    std::string parent_evaluation;
};

// The catalog prefix of an evaluation source, which answers the present model on demand: live:eval.reply,
// live:eval.reply.<key> and every other view that run.eval publishes.
inline constexpr std::string_view kOnDemandCatalogPrefix = "live:eval.";

inline bool is_on_demand_catalog(std::string_view catalog) {
    return catalog.rfind(kOnDemandCatalogPrefix, 0) == 0;
}

// True when `text` (an entry such as "panel: live:eval.reply.scan") names an evaluation source.
inline bool mentions_on_demand_catalog(std::string_view text) {
    return text.find(kOnDemandCatalogPrefix) != std::string_view::npos;
}

// What the page knows of the run that supplies the sources: no run of the app and no attached script, the run of the
// shipped demo that the person did not start yet, a run that goes on (starting, running or paused), or a run that
// ended (finished, exited or failed).
enum class RunPhase { none, not_started, live, ended };

// The state name of RunPhase::not_started. A run reports each other state itself, and only the app knows this one.
inline constexpr char kRunNotStarted[] = "not_started";

// The title of a run that failed, in the run bar and in each panel that waits for that run.
inline constexpr char kRunFailedTitle[] = "Run Failed";

// The button that holds the run or continues it: in the run bar, in a control of a blueprint and in the Graph. A press
// in the state pausing cancels the pause before the script reaches a checkpoint, thus it continues the run too.
inline bool resumes_run(std::string_view state) { return state == "paused" || state == "pausing"; }
inline const char* run_button_label(std::string_view state) { return resumes_run(state) ? "Resume" : "Pause"; }

// After a press that cancels a pause: the text until the script answers, and the text after its yes.
inline constexpr char kResumeRequested[] = "Resume requested.";
inline constexpr char kResumed[] = "Resumed.";

// The phase of the run whose `state` the page shows. A run of the app keeps its phase when the app is not attached to
// it. An attached script that has not ended is live, also before its first step (state none).
inline RunPhase run_phase(bool attached, std::string_view state) {
    if (state == kRunNotStarted) return RunPhase::not_started;
    if (state == "finished" || state == "exited" || state == "failed") return RunPhase::ended;
    return attached || !(state.empty() || state == "none") ? RunPhase::live : RunPhase::none;
}

struct SourceGate {
    std::size_t ready = 0;
    std::size_t total = 0;
    std::optional<std::int64_t> step;
    std::string missing;
    bool unavailable = false;
    // The source cannot come from any run: a source that the script chose and the piece does not bind, or a frame
    // cache that failed. Without it, an unavailable source is one that has no data yet.
    bool fault = false;
    std::map<std::string, SourceState> sources;
    bool complete() const { return ready == total; }
};

// A timed source is ready at its own cadence once it has a complete publication at or before the cursor.
inline SourceGate source_gate(const std::vector<BoundSource>& sources, std::optional<std::int64_t> cursor = {}) {
    SourceGate out;
    for (const auto& s : sources)
        if (s.step && (!cursor || *s.step <= *cursor) && (!out.step || *s.step > *out.step)) out.step = s.step;
    for (const auto& s : sources) {
        const std::string& key = s.source.empty() ? s.slot : s.source;
        auto& state = out.sources[key];
        // An on-demand evaluation answers the present model, and a source that keeps no history has no
        // older copy, thus each is in range at any cursor (rules H1 and G1).
        const bool in_range = s.on_demand || s.no_history || !cursor || !s.step || *s.step <= *cursor;
        if (!s.on_demand && s.state == SourceState::unavailable) state = SourceState::unavailable;
        else if (state == SourceState::ready && !s.on_demand && (!in_range || s.state != SourceState::ready))
            state = SourceState::pending;
    }
    out.total = out.sources.size();
    for (const auto& [key, state] : out.sources) {
        if (state == SourceState::ready) ++out.ready;
        else {
            if (out.missing.empty() || state == SourceState::unavailable) out.missing = key;
            out.unavailable |= state == SourceState::unavailable;
        }
    }
    return out;
}

// A source without data yet waits for the run: "Waiting for Data" before a run starts, and while the run goes on.
// "Source Unavailable" stays for a fault. A run that does not go on has its own text (run_state_text()).
inline const char* source_gate_title(const SourceGate& gate) {
    if (!gate.unavailable) return "View Loading";
    return gate.fault ? "Source Unavailable" : "Waiting for Data";
}

inline LoadStage source_load_stage(const SourceGate& gate) {
    if (!gate.total) return {LoadStageId::frame, "Waiting for the first frame"};
    if (gate.complete()) return {LoadStageId::upload, "Uploading to the GPU"};
    return {LoadStageId::sources, "Receiving sources", LoadUnits{static_cast<std::int64_t>(gate.ready),
                                                                  static_cast<std::int64_t>(gate.total)}};
}

inline std::string source_gate_detail(const SourceGate& gate, RunPhase phase = RunPhase::none) {
    if (gate.unavailable) {
        if (gate.fault) return "No data for the source " + gate.missing + ".";
        if (phase == RunPhase::live) return "No data for the source " + gate.missing + " yet.";
        // The app owns the run of the shipped demo, and the page bar has the control that starts it.
        if (phase == RunPhase::not_started) return "Select Run, and the views fill with live data.";
        return "Run your script with Python, and Caliper App attaches to it.";
    }
    if (gate.complete()) return std::to_string(gate.ready) + " of " + std::to_string(gate.total) + " sources are ready.";
    return source_load_stage(gate).description();
}

struct WaitText {
    std::string title;
    std::string detail;
    bool run = false;   // the state of the run gives the text, not the gate
};

// The text for a run that does not go on, with the next step for the person.
inline std::optional<WaitText> run_state_text(std::string_view state) {
    if (state == kRunNotStarted) return WaitText{"Run Not Started", "Start the run for live data.", true};
    if (state == "paused") return WaitText{"Run Paused", "Resume the run for more steps.", true};
    if (state == "finished") return WaitText{"Run Finished", "Scrub the retained steps, or start a new run.", true};
    if (state == "exited" || state == "failed")
        return WaitText{state == "failed" ? kRunFailedTitle : "Run Ended",
                        "Open a retained step, or start the run again.", true};
    return {};
}

// The text of a panel that waits for its sources, on the page and in the answer of panel.data. It is empty while the
// sources come: the page then shows the progress of the load. No run corrects a fault, and before the first run of the
// shipped demo the gate names the control that starts it, thus the gate gives both texts.
inline std::optional<WaitText> panel_wait_text(const SourceGate& gate, bool attached, std::string_view state) {
    if (!gate.fault && state != kRunNotStarted)
        if (auto text = run_state_text(state)) return text;
    if (!gate.unavailable) return {};
    return WaitText{source_gate_title(gate), source_gate_detail(gate, run_phase(attached, state))};
}

}  // namespace caliper
