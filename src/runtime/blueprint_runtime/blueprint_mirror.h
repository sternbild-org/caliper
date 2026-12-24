#pragma once
// The browser's mirror of the app's session (design: Browser Session Control, PR 1): what the app's
// blueprint runtime reads when it draws in the browser module, filled from the snapshots that the page
// receives from the app (page.snapshot, core/session/page_snapshot.h).
//
//   - panels(): a BlueprintPanelSource that answers each panel's resolved data from the last frame,
//     with the catalog's revision and each panel's generation as the app gives them, so that the
//     runtime prepares a panel again only when its data changed;
//   - values(): a ValueStore with the app's states, control values and picks;
//   - history(): a StepHistorySource with the app's cursor, kept steps, resources at the cursor and
//     the kept values that bound texts read; it resolves no window, because the app resolves the data;
//   - run(): a RunControl that shows the app's run state, its attachment and progress, and refuses
//     every request, because a control sends its command to the app (blueprint_live_host.h);
//   - events(): an EventSink that keeps nothing;
//   - pieces(): the workspace pieces that the blueprint pins, as their folders hold them.
//
// The person's own window (set_person_window()) shows the run's controls as the app shows them, and
// the page sends their commands to the app. A viewer's page shows them as read-only.
//
// The browser session shares the cursor, states and picks of Caliper App.
// A viewer keeps local edits, including a private cursor. A saved instrument that the app does not have
// open comes with its panels' data only, as panel.data reads it. Frame thread only. Nothing here throws.
#include "runtime/blueprint_runtime/blueprint_runtime.h"

#include <core/session/event.h>
#include <core/session/frame_snapshot.h>
#include <core/session/history.h>
#include <core/session/page_snapshot.h>
#include <core/session/piece_library.h>
#include <core/session/run_control.h>
#include <core/session/values.h>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace caliper_host {

class BlueprintMirror {
public:
    BlueprintMirror();
    ~BlueprintMirror();
    BlueprintMirror(const BlueprintMirror&) = delete;
    BlueprintMirror& operator=(const BlueprintMirror&) = delete;

    struct Applied {
        bool blueprint = false;   // a new blueprint: the runtime gets it with set_blueprint()
        bool reload_pieces = false;  // drop cached programs before the next draw
        bool scope = false;       // a different instrument, app state, run or workspace
        bool pending = false;     // retain the last complete view until a new snapshot arrives
        bool stage_workspace = false; // ready for a separate browser draw before replacing this mirror
        bool drop_override = false;
        bool frame = false;       // a new frame
        std::string why;          // why the snapshot was not applied; empty when it was
    };
    // Applies one snapshot. A part that is absent keeps what the mirror has.
    Applied apply(const caliper_builder::PageSnapshot& snapshot, bool defer_workspace = false);

    const std::optional<caliper_builder::blueprint::Blueprint>& blueprint() const { return blueprint_; }
    const caliper_builder::FrameSnapshot& frame_snapshot() const { return frame_; }
    const std::string& instrument() const { return instrument_; }
    const std::string& workspace_generation() const { return workspace_generation_; }
    bool open_in_app() const { return open_in_app_; }
    // The versions that the next request names as known_blueprint and known_frame.
    const std::string& blueprint_version() const { return blueprint_version_; }
    const std::string& frame_version() const { return frame_version_; }
    // The browser's cursor override for the next request. A held step sends an integer.
    // Explicit live sends null. With neither override, the request follows the app cursor.
    std::optional<std::int64_t> page_step() const;
    bool page_live() const;
    // The refusals that the app's panels show, by panel, from the last frame.
    const std::map<std::string, caliper_builder::SnapshotNotice>& notices() const { return notices_; }
    // What the loading surfaces of the app's page read besides the run, from the last frame
    // (PageFrame::load_state, load_reason and load_shaders).
    const std::string& load_state() const { return load_state_; }
    const std::string& load_reason() const { return load_reason_; }
    const std::optional<caliper::LoadUnits>& load_shaders() const { return load_shaders_; }
    // The run bar of the app window (PageFrame::readout).
    const std::optional<caliper_builder::RunReadout>& readout() const { return readout_; }

    BlueprintPanelSource& panels();
    caliper_builder::ValueStore& values() { return values_; }
    caliper_builder::StepHistorySource& history();
    caliper_builder::RunControl& run();
    caliper_builder::EventSink& events();
    // Whether the page is the person's own window, which sends the commands of the run's controls to the
    // app: then run() shows the app's control state and its reason. Else every control bound to the run
    // shows that this page only reads. Default false.
    void set_person_window(bool person);
    const caliper_builder::MemoryWorkspacePieces& pieces() const { return pieces_; }

    // The keys of a private viewer, which later snapshots leave alone.
    const std::set<caliper_builder::InputKey>& local_keys() const { return local_; }

    struct Parts;

private:
    // The keys whose version moved since the mirror last applied a snapshot: the person's changes.
    void note_local_changes();

    std::unique_ptr<Parts> parts_;
    caliper_builder::FrameSnapshot frame_;
    std::optional<caliper_builder::blueprint::Blueprint> blueprint_;
    std::string instrument_, workspace_generation_;
    bool open_in_app_ = false;
    std::string blueprint_version_, frame_version_;
    std::uint64_t document_id_ = 0;
    caliper_builder::ValueStore values_;
    caliper_builder::MemoryWorkspacePieces pieces_;
    std::map<std::string, caliper_builder::SnapshotNotice> notices_;
    std::string load_state_, load_reason_;
    std::optional<caliper::LoadUnits> load_shaders_;
    std::optional<caliper_builder::RunReadout> readout_;
    std::map<caliper_builder::InputKey, std::uint64_t> applied_versions_;
    std::set<caliper_builder::InputKey> local_;
};

}  // namespace caliper_host
