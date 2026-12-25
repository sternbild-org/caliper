#pragma once
// The snapshot of one frame (design: Frame Snapshot). After each drain the session sequence publishes
// one FrameSnapshot of what the instrument page shows (Session::publish_frame). The draw of
// Caliper App reads it, page.snapshot returns it, and Caliper Web decodes its parts into the same
// types (page_snapshot.h). A reader on any thread holds it through a shared pointer and never
// changes it.
//
// A member is one of two kinds:
//   - a value, which the publication copies: the cursor, the kept steps, the values of the states;
//   - a shared constant payload behind a pointer: the blueprint part, the data of one panel, a
//     tensor, the bytes of a resource. Two snapshots that hold the same payload hold the same pointer.
// No member is a GPU object. A draw keys its textures and buffers by the pointer of a payload and
// releases them at the frame boundary at which the snapshot stops to hold that payload. A payload
// owns nothing that needs the frame thread for its end, because the last reader can be the encoder
// thread of Caliper API.
#include <core/blueprint/blueprint.h>
#include <core/blueprint/validate.h>
#include <core/catalog/catalog_entry.h>
#include <core/session/page_snapshot.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace caliper_builder {

// The blueprint part: everything that changes only when the shown document changes. All frames
// between two edits share one object.
struct PageBlueprint {
    std::string instrument;       // the workspace id of the shown instrument, "" for one never saved
    std::uint64_t document = 0;   // the identity of the open document
    // The blueprint that the window shows, held together with its document.
    std::shared_ptr<const blueprint::Blueprint> blueprint;
    // That blueprint as the panels resolve it, with the evaluation sources of its instrument.
    blueprint::Blueprint resolved;
    std::string text;      // blueprint::to_snapshot_text()
    std::string version;   // of the text
    bool dirty = false;   // unsaved changes in the displayed document
    bool has_workspace_pins = false;
    std::map<std::string, std::string> program_pins;   // program to the hash of its pinned piece
    std::vector<std::string> text_sources;             // the sources whose kept value a bound text reads
};

struct EvaluationFrame;

struct PageRead {
    std::shared_ptr<const PageBlueprint> blueprint;
    std::shared_ptr<const PageFrame> frame;
    std::string frame_version;
    // Only for a page of FrameSnapshot::pages, for the freshness rule of the app. The app window has its own in the graph.
    std::shared_ptr<const EvaluationFrame> evaluations = {};
};

struct FrameCatalog {
    std::uint64_t revision = 0;
    std::map<std::string, CatalogEntry> entries;
    static blueprint::ResolvedSource source(const CatalogEntry& entry);
    static blueprint::SourceResolver resolver(std::shared_ptr<const FrameCatalog> sources);
};

struct OpenBlueprint;
struct FramePermissions;
struct FrameApprovals;
struct FrameGraph;
struct JobEvent;
class CommandHistory;

// A local editor can show a draft before the instrument displays it.
struct EditorPage {
    std::shared_ptr<const OpenBlueprint> document;
    std::shared_ptr<const PageBlueprint> blueprint;
    std::shared_ptr<const PageFrame> page;
    // The evaluations of this blueprint. Without a draft they are the object that FrameGraph has.
    std::shared_ptr<const EvaluationFrame> evaluations;
};

struct PreviewPage {
    std::string id;
    std::shared_ptr<const PageBlueprint> blueprint;
    std::shared_ptr<const PageFrame> page;
};

struct FrameSnapshot {
    // Grows by one with each new object of a session.
    std::uint64_t sequence = 0;
    // The last journal sequence number that the snapshot includes.
    std::uint64_t journal_seq = 0;
    // The last completed command that the snapshot includes (CommandQueue::completed). A command that changes
    // nothing on the page also has a snapshot that includes it. The number is not a part of `frame_version`.
    std::uint64_t completed = 0;
    // The Builder palette and source validation share the entries of this revision.
    std::shared_ptr<const FrameCatalog> catalog;
    // Local window parts. The page writer only receives the displayed instrument.
    std::shared_ptr<const FramePermissions> permissions;
    std::shared_ptr<const FrameApprovals> approvals;
    std::shared_ptr<const std::vector<JobEvent>> jobs;
    std::shared_ptr<const FrameGraph> graph;
    EditorPage editor;
    PageRead file;    // A file outside the workspace belongs to this window alone.
    std::shared_ptr<const PreviewPage> preview;
    std::uint64_t edit_version = 0;
    std::shared_ptr<const CommandHistory> history;
    bool history_job_open = false;
    // Null when the window shows no instrument. `page` is null then too.
    std::shared_ptr<const PageBlueprint> blueprint;
    std::shared_ptr<const PageFrame> page;
    // The version of `page` as page.snapshot gives it, before the parts that only its writer adds.
    std::string frame_version;
    // The page of each other instrument that a browser window shows, by instrument ID.
    std::map<std::string, PageRead> pages;
    // What the bars say about the project (Session::set_page_project), null in a session without the app. The same content
    // is the same object, and the version is of the content.
    std::shared_ptr<const PageProject> project;
    std::string tabs_version;
    // The ink of the pad in the app window (Session::set_page_ink), null while the window shows no pad. The version is of
    // the content.
    std::shared_ptr<const PageInk> ink;
    std::string ink_version;
    // The pen input of the pages that the ink does not have yet. The pad of the app window paints it.
    std::shared_ptr<const StrokeInputs> stroke_inputs;
    // The page of `instrument`, or of the app window for an empty ID. Empty when no window shows it.
    PageRead page_of(const std::string& instrument) const;
};

}  // namespace caliper_builder
