#pragma once
// The snapshot of the session that the browser's instrument page draws from (the command
// page.snapshot; design: Browser Session Control, PR 1). The app's blueprint runtime, compiled into
// the browser module, draws an instrument that a window shows from it, through a mirror of the
// session (src/runtime/blueprint_runtime/blueprint_mirror.h). It has two parts, each with its own
// version, and a page that sends the versions it holds gets only the parts that changed:
//   - the blueprint part: the open blueprint and the workspace pieces that its programs pin, which
//     change only when the blueprint or a piece changes;
//   - the frame part: everything that the runtime reads in a frame, complete in each answer: the
//     data of every panel (panel_snapshot.h), the values of the states and controls, the last pick
//     of each panel, the cursor and the kept steps, the published resources at the cursor, the kept
//     values that bound texts read, the run's state and progress, what the loading surfaces read, and
//     the panels' notices.
//
// The answer to a window of the person also has the tabs of the project and the facts of its bars that the app words
// (PageProject), and the approval cards of the runs that its browser session asked for (PageApprovals), with one version
// for all of them. When the app window shows the pad of Stroke Evidence, that answer also has the ink of the pad
// (PageInk), again with its own version: it changes many times in a second, and it is small beside a frame.
//
//   {"instrument", "displayed", "blueprint_version", "frame_version", "completed", "tabs_version"?,
//    "tabs"?: [{"id", "name", "refusal"?, "original"?, "unsaved"?, "unread"?, "loss"?}], "workspace"?, "allow_all"?,
//    "device"?, "link"?: {"text", "note"?, "tone"}, "agent"?: {"text", "note"?, "tone"}, "tabs_busy"?: true,
//    "save"?: {"id", "name", "state", "copy"?: true, "error"?}, "run"?: {"script", "args", "again"},
//    "stop"?: {"run", "stopping"},
//    "approvals"?: [{"id", "command", "who", "what", "loss"?, "detail"?, "body_lines"?}],
//    "decided"?: [{"id", "ok", "code"?, "message"?, "approval"?}], "ink_version"?,
//    "ink"?: {"panel", "pixels", "writable", "updating", "missing", "connected",
//             "taken": {"<window>": {"gesture", "points", "open"}}},
//    "blueprint"?: {"text", "pieces": [{"name", "version", "manifest", "files": {"<file>": text}, "error"?}]},
//    "frame"?: {"catalog_revision", "panels": [panel], "shown"?: [shown panel], "states": {id: value}, "controls": {id: value},
//               "picks": {panel: pick}, "run": "<run>", "cursor": cursor, "page_step"?: step | null,
//               "kept_steps": [[first, stride, count]],
//               "resources": [{"key", "first", "last", "versions", "keep", "stride", "bytes",
//                              "fields": [{"name", "type", "offset"}], "at"?: version}],
//               "kept_values": [{"source", "step", "tensor"}], "run_state": state | null,
//               "progress": progress | null, "load": {"state", "shaders": [done, total] | null},
//               "notices": {panel: {"command", "code", "message", "where"}},
//               "late"?: {panel: {"step", "age_ms"}}, "app_evaluates"?: true,
//               "program_entities": {scene: {path: own path}}}}
//
// Everything here is written field by field and read back to the same values, except the time in "late", which a reader
// has in its own clock. Nothing here throws.
#include <core/load_stage.h>
#include <core/loaders/tensor.h>
#include <core/session/approval_card.h>
#include <core/session/history.h>
#include <core/session/late_panel.h>
#include <core/session/page_ink.h>
#include <core/session/page_tab.h>
#include <core/session/panel_data.h>
#include <core/session/program_host.h>
#include <core/session/resolve.h>
#include <core/session/run_control.h>
#include <core/session/shown_panel.h>
#include <core/session/values.h>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_builder {

// A workspace piece authorized for the viewer (piece_library.h, workspace_piece_from_files()).
struct SnapshotPiece {
    std::string name;
    std::uint32_t version = 1;
    std::string manifest;
    std::map<std::string, std::string> files;
    // The folder, pin or provenance refusal. The text fields are empty, and the page's memory form
    // answers the same error.
    Error error;
};

// What one published resource keeps, and its newest version at or before the cursor.
struct SnapshotResource {
    KeptResource kept;
    std::optional<ResourceVersion> at;
};

// A source's newest kept value at or before the cursor, for the bound texts that read it.
struct SnapshotKeptValue {
    std::string source;
    std::int64_t step = 0;
    TensorData value;
};

// The refusal of the last command that a piece of a panel sent, or else of a program that the panel
// reads, as the app's panel shows it.
struct SnapshotNotice {
    std::string command;                 // the name of the command, or "Program <id>"
    Error error;
};

struct PageFrame {
    std::uint64_t catalog_revision = 0;
    // Every panel of the blueprint, in its order. Shared, because the session keeps the data of a
    // panel whose generation did not change for the next snapshot.
    std::vector<std::shared_ptr<const PanelData>> panels;
    // The form of each panel, in blueprint order, also for a private cursor or a saved page.
    std::vector<std::shared_ptr<const ShownPanel>> shown;
    // A window supplies its visible panel IDs. A held panel already has a complete display.
    bool waiting_for_sources(const std::vector<std::string>& visible) const;
    // The decoded UI audio descriptions, by panel and slot. The corresponding tensor has no samples.
    std::map<std::string, PanelAudioSources> audio_sources;
    std::map<std::string, nlohmann::json> states;     // each state variable's value
    std::map<std::string, nlohmann::json> controls;   // each control's value, for those that hold one
    std::map<std::string, PickFields> picks;          // each panel's last pick
    std::string run;
    std::string workspace_generation;    // optional display identity, stable for the session
    CursorState cursor;                    // the app's cursor
    // The requested page cursor. A step holds the page. Explicit live uses page_live and
    // travels as a null page_step. Without an override, the frame uses the app cursor.
    std::optional<std::int64_t> page_step;
    bool page_live = false;
    KeptSteps kept_steps;
    std::vector<SnapshotResource> resources;
    ResourceFrames resource_frames;   // native prefetch only, absent on the wire
    std::vector<SnapshotKeptValue> kept_values;
    std::optional<RunState> run_state;   // absent without a run control
    // RunControl::control_session(): the attachment of the run that the frame shows. A control of
    // the person's browser window sends it with its command, as the app window does, so that a
    // value never reaches a run that the control did not show (session.cpp, run_cmd). Only the
    // person's windows get it, because it names the script's process.
    std::string run_attachment;
    nlohmann::json progress;             // RunControl::progress_state(), null when none
    // A requested run can end before attachment. This marker releases the
    // previous run in both page hosts, even when no failure reason exists.
    static constexpr char kRestartFailed[] = "restart_failed";
    bool restart_failed() const { return load_state == kRestartFailed; }

    // What the loading surfaces of the app's page read besides run_state (src/runtime/loading/workspace_loading.h):
    // the state of the run that the page waits for (awaited_run(), or the state that Session::set_page_run_transition()
    // gives), why that run failed (RunFailure::shared, else empty), and while the attached script compiles the
    // blueprint's programs, how many of them it compiled (program_compile_units()).
    std::string load_state;
    std::string load_reason;
    std::optional<caliper::LoadUnits> load_shaders;
    // The run bar of the app window, absent while the app shows no run and in a session without the app. Only the
    // person's windows get its readings. A viewer gets the state, the step and the rate, but none of its readings.
    std::optional<RunReadout> readout;
    std::map<std::string, SnapshotNotice> notices;
    // Empty in the normal flow of a run. On the wire each entry has its step and the age of the data in the moment of
    // the answer, because the two machines have their own clocks, and a reader counts on from there. Only the person's
    // windows get it.
    LatePanels late;
    // The app window draws the panels of this instrument, thus its pieces run the evaluations that the states of the
    // instrument ask for. The controls of a page that only write a state are of use then. Only the person's windows get
    // it, because a viewer writes no state of the session.
    bool app_evaluates = false;
    ProgramEntities program_entities;    // the entities that a live scene panel hides or gives another path
};

// The shown panel `panel` of the frame, or null when the frame has none for it.
const ShownPanel* shown_panel(const PageFrame& frame, std::string_view panel);

// The value of a reference in the published frame, before the reference default.
nlohmann::json frame_value(const PageFrame& frame, const blueprint::Reference& ref);
// The same reading with `states` in place of the states of the frame: a window reads its own asked values.
nlohmann::json frame_value(const PageFrame& frame, const blueprint::Reference& ref,
                           const std::map<std::string, nlohmann::json>& states);

// The approval cards that the windows of one browser session show and decide: the run starts and forks that this session
// asked for (browser_owns_run_approval()). Each other card is for the app window alone.
struct PageApprovals {
    struct Card {
        std::string id, command;
        ApprovalCardText text;
    };
    std::vector<Card> waiting;   // oldest first
    // The answer to each command of the session that waits no longer, without its output, while the registry keeps it. A
    // card with no answer here was withdrawn.
    std::map<std::string, CommandResult> decided;
    std::string version;
};

struct PageSnapshot {
    std::string instrument;
    bool displayed = false;
    std::string blueprint_version;
    std::string frame_version;
    std::uint64_t completed = 0;   // FrameSnapshot::completed
    // The blueprint part: present when the page's version differs.
    std::optional<std::string> blueprint_text;   // blueprint::to_snapshot_text()
    std::vector<SnapshotPiece> pieces;
    // The frame part: present when the page's version differs.
    std::optional<PageFrame> frame;
    // The project: present when the page's version differs. A viewer gets no project and no version, and a session
    // without the app has none.
    std::shared_ptr<const PageProject> project;
    // Beside the project, null for a browser session that asked for no run.
    std::shared_ptr<const PageApprovals> approvals;
    std::string tabs_version;   // of the project and the cards
    // The ink of the pad: present when the page's version differs. Both are absent for a viewer, and while the app window
    // does not show the pad of this instrument.
    std::shared_ptr<const PageInk> ink;
    std::string ink_version;
};

nlohmann::json page_snapshot_json(const PageSnapshot& snapshot);
// The same form with `frame` as the frame part, or without one for null. A frame that several
// snapshots share is written from where it is, with no copy.
enum class PageAudience { person, viewer };
nlohmann::json page_snapshot_json(const PageSnapshot& snapshot, const PageFrame* frame, PageAudience audience);

// The PageSnapshot that page_snapshot_json() wrote; `why` names the first field that does not decode.
struct PageSnapshotDecode {
    PageSnapshot snapshot;
    std::string why;
    bool ok() const { return why.empty(); }
};
PageSnapshotDecode page_snapshot_from_json(const nlohmann::json& value);

// The blueprint part's pieces, as page_snapshot_json() writes them under blueprint.pieces.
nlohmann::json snapshot_pieces_json(const std::vector<SnapshotPiece>& pieces);

// The parts of a snapshot written field by field, for their own tests.
nlohmann::json pick_snapshot_json(const PickFields& pick);
bool pick_from_snapshot_json(const nlohmann::json& value, PickFields* out, std::string* why);
nlohmann::json run_state_snapshot_json(const RunState& state, PageAudience audience = PageAudience::person);
bool run_state_from_snapshot_json(const nlohmann::json& value, RunState* out, std::string* why);

}  // namespace caliper_builder
