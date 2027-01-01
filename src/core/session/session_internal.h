// session_internal.h: private types, helpers, and Session::Impl declaration
// shared across session.cpp, session_catalog.cpp, session_blueprint.cpp,
// session_preview.cpp, and session_permissions.cpp.
#pragma once

#include <core/session/session.h>

#include <core/catalog/catalog_entry.h>
#include <core/commands/command_table.h>
#include "core/session/command_jobs.h"
#include <core/commands/schema.h>
#include <core/commands/sha256.h>
#include <core/loaders/inference.h>
#include <core/session/loader_catalog.h>
#include <core/loaders/loader.h>
#include <core/loaders/paths.h>
#include <core/session/interactive_commands.h>
#include <core/session/intervene_commands.h>
#include <core/session/line_diff.h>
#include <core/session/panel_data.h>
#include <core/session/piece_commands.h>
#include <core/session/program_commands.h>
#include <core/session/resource_commands.h>
#include <core/session/blueprint_edit.h>
#include <core/blueprint/format.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "protocol/caliper_codes.gen.h"
#include "core/session/instrument_files.h"
#include "core/session/util.h"
#include "core/session/session_state.h"
#include "core/workspace/workspace_files.h"

namespace caliper_builder {

namespace session_internal {

namespace fs = std::filesystem;
using nlohmann::json;

inline constexpr std::size_t kMaxQueryJson = std::size_t(8) << 20;  // data.query rows, as the table says

inline CommandOutput fail(std::string code, std::string message, std::string where = {}) {
    return CommandOutput::fail(Error(std::move(code), std::move(message), std::move(where)));
}

inline bool user_origin(CommandOrigin o) { return o == CommandOrigin::ui || o == CommandOrigin::builder; }

inline std::string str_arg(const json& args, const char* key, const std::string& fallback = {}) {
    const auto it = args.find(key);
    return it != args.end() && it->is_string() ? it->get<std::string>() : fallback;
}

inline std::int64_t int_arg(const json& args, const char* key, std::int64_t fallback) {
    const auto it = args.find(key);
    if (it == args.end() || !it->is_number()) return fallback;
    return static_cast<std::int64_t>(it->get<double>());
}

inline bool bool_arg(const json& args, const char* key, bool fallback) {
    const auto it = args.find(key);
    return it != args.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

inline std::vector<std::int64_t> int_list_arg(const json& args, const char* key) {
    std::vector<std::int64_t> out;
    const auto it = args.find(key);
    if (it == args.end() || !it->is_array()) return out;
    for (const auto& v : *it)
        if (v.is_number()) out.push_back(static_cast<std::int64_t>(v.get<double>()));
    return out;
}

inline Error conflict(const std::string& what) {
    return Error(caliper_codes::kHistoryConflict,
                 "The open blueprint changed since this step, so " + what + " would overwrite a change it never saw.");
}

inline const char* loader_status(const std::string& s) {
    if (s == "ok") return "ok";
    if (s == "error") return "failed";
    return "never_run";
}

// The text of a loader's reader, from its recipe or its path's extension.
inline std::string reader_text(const Loader& l) {
    const auto r = declared_reader(l);
    return r ? reader_name(*r) : "";
}

// The fixed part of a path or glob: the segments before the first with a
// wildcard, and whether there was one.
inline std::pair<fs::path, bool> fixed_part(const fs::path& pattern) {
    fs::path fixed;
    for (const auto& part : pattern) {
        const std::string s = part.u8string();
        if (s.find_first_of("*?") != std::string::npos) return {fixed, true};
        fixed /= part;
    }
    return {fixed, false};
}

}  // namespace session_internal

// The open blueprint and where it came from. `id` names the document, so that an
// undo can tell it apart from another blueprint opened since.
struct Document {
    std::uint64_t id = 0;
    blueprint::Blueprint blueprint;
    std::optional<std::string> instrument_id;  // workspace folder id under instruments/<id>/, when associated
    std::optional<std::string> path;  // relative to the workspace
    std::string saved_text;           // the canonical text when last opened or saved
    bool staged = false;              // held offscreen until blueprint.check passes
    CommandOrigin staged_origin = CommandOrigin::ui;
    // The agent's temporary view. It never enters the blueprint or an undo record.
    std::map<std::string, blueprint::SavedView> staged_orbits;
    std::optional<blueprint::Blueprint> displayed_blueprint;
    std::optional<std::string> displayed_instrument_id;
    std::optional<std::string> displayed_path;
    std::string displayed_saved_text;

    std::optional<blueprint::SavedView> staged_orbit(const std::string& panel) const {
        if (staged) {
            const auto it = staged_orbits.find(panel);
            if (it != staged_orbits.end()) return it->second;
        }
        return std::nullopt;
    }
    void discard_unused_orbits() {
        for (auto it = staged_orbits.begin(); it != staged_orbits.end();) {
            const auto* panel = blueprint.find_panel(it->first);
            if (!staged || !panel || panel->entities.empty()) it = staged_orbits.erase(it);
            else ++it;
        }
    }

    bool saved_file_changed = false;
    bool dirty() const { return saved_file_changed || !path || blueprint::to_toml(blueprint) != saved_text; }
    void display_working() {
        displayed_blueprint = blueprint;
        displayed_instrument_id = instrument_id;
        displayed_path = path;
        displayed_saved_text = saved_text;
    }
};

nlohmann::json document_fields(const Document& d);
std::shared_ptr<Document> read_document(const nlohmann::json& value);
// Whether an undo record opens, replaces or edits the document with this id.
bool undo_names_document(const UndoRecord& record, std::uint64_t id);

struct LoadedBlueprint {
    Error error;
    blueprint::Blueprint blueprint;
    std::optional<std::string> instrument_id;
    std::string manifest_name;
    std::string path;  // relative to the workspace
    std::vector<blueprint::Diagnostic> diagnostics;
};

// A stacked preview: the open blueprint with the edits of `stack` applied, kept in
// `shadow`, which was last computed from `base`.
struct Preview {
    std::string id;
    std::uint64_t doc = 0;  // the document it was begun on
    blueprint::Blueprint base;
    blueprint::Blueprint shadow;
    std::vector<CommandInvocation> stack;  // the edits that changed the shadow, in order, without dry_run
    std::size_t bytes = 0;                 // their arguments as JSON text
    std::string panel;                     // the scope: a panel or a source, or neither
    std::string source;
};

// Only the drain replaces a version. A read extends the idle period under doc_mutex
// without a write to the version that the checkpoint writer or another reader holds.
struct PreviewEntry {
    std::shared_ptr<const Preview> version;
    std::chrono::steady_clock::time_point used;
    Error conflict;
};

struct PreviewPage;
struct PageInputs;
struct PageUpdates;
struct PageSnapshotCache;   // session_page_snapshot.cpp
struct PageCursor;

// What the session holds for one instrument. The values, the controls and the picks are the work of the
// person: they stay until the instrument goes or the session closes. What a page reads from the instrument
// ends when no window shows it (leave()).
struct InstrumentState {
    // `part` names the instrument in the step history. It is never used again, and a rename does not change it.
    InstrumentState(std::string name, StepHistory& steps, std::uint64_t part)
        : key(std::move(name)), part(std::to_string(part)), history(steps, this->part), edit_history(steps, this->part, true) {}
    std::string key;                                // Session::Impl::working_key()
    const std::string part;
    InstrumentHistory history;                      // the step history as this instrument reads it
    ValueStore values;
    std::optional<blueprint::Blueprint> blueprint;  // the one that the values were last reset for

    // While a staged edit of this instrument waits: the blueprint that the window shows, and the step history
    // as the edit reads it. `blueprint` is then the edit. The work of the person is one for both, and each
    // blueprint reads its own sources. Under doc_mutex, because a worker can resolve a panel.
    std::optional<blueprint::Blueprint> shown;
    InstrumentHistory edit_history;
    InstrumentHistory& open_history() { return shown ? edit_history : history; }

    // What a page keeps between two reads (session_page_snapshot.cpp): the page at the cursor of the session,
    // and the last page that asked for a cursor of its own. Then the refusals that the panels show, with the
    // document, the run and the attachment that they belong to (Session::note_page_command).
    std::shared_ptr<PageSnapshotCache> pages, own_pages;
    std::shared_ptr<PageInputs> inputs;
    std::map<std::string, SnapshotNotice> notices;
    std::uint64_t notice_document = 0;
    std::string notice_run, notice_attachment;

    bool is_for(const blueprint::Blueprint& bp) const {
        return blueprint && *blueprint == bp && blueprint->evaluation_owner == bp.evaluation_owner &&
               blueprint->script_ids == bp.script_ids;
    }
    void reset(const blueprint::Blueprint& now) {
        blueprint = now;
        values.reset(now);
    }
    void leave() {
        pages.reset();
        own_pages.reset();
        inputs.reset();
        notices.clear();
    }
};

// The values that a reader of `blueprint` gets. They are the values of the state. A staged draft of the
// same instrument can remove an input that the window still shows, or change its type. The reader then gets
// the values that fit its blueprint, and the start value of each other input.
class ShownValues {
public:
    ShownValues(const InstrumentState& state, const blueprint::Blueprint& blueprint) : values_(&state.values) {
        if (values_->fits(blueprint)) return;
        fitted_ = values_->clone();
        fitted_->reset(blueprint);
        values_ = fitted_.get();
    }
    const ValueStore& get() const { return *values_; }

private:
    std::unique_ptr<ValueStore> fitted_;
    const ValueStore* values_;
};

// The blueprint that a window shows. For the window of the app it is the open one, or while a staged one waits
// for its check, the one shown before it. `blueprint` points into `doc` and is null when nothing shows.
struct ShownDocument {
    std::shared_ptr<const Document> doc;
    const blueprint::Blueprint* blueprint = nullptr;
    std::optional<std::string> instrument;
    // Null for a saved instrument that no window shows. Its page has no values, steps, resources or run.
    InstrumentState* state = nullptr;
    InstrumentHistory* history = nullptr;   // the step history as this blueprint reads it
};

struct Session::Impl {
    explicit Impl(LuauChecks provider_checks) : checks(provider_checks) {}
    // The function references remain valid across asynchronous command work.
    const LuauChecks checks;

    // Declared first, so that it outlives the journal that feeds it.
    std::shared_ptr<EventRing> events;
    std::atomic<RunControl*> run_control{nullptr};
    std::atomic<ModelRunner*> model_runner{nullptr};
    std::atomic<ChatControl*> chat_control{nullptr};
    std::atomic<ProgramHost*> program_host{nullptr};
    std::atomic<DrawStatusHost*> draw_host{nullptr};
    // What the program host was last given (show_programs()), and what it gave the programs in the script,
    // by the key of the instrument state. Under script_programs_mutex, because each thread scopes a blueprint.
    std::optional<std::vector<HostedInstrument>> hosted;
    ProgramHost* hosted_by = nullptr;
    std::atomic<bool> hosts_dirty{false};
    mutable std::mutex script_programs_mutex;
    ShownPrograms script_programs;
    std::string open_state_key;                     // of the open blueprint
    ScriptPrograms programs_in_script(const std::optional<std::string>& instrument, std::uint64_t document) const;
    std::string workspace;
    // What set_page_run_transition() gave, and the runner's last list, under page_run_mutex. A read never waits on the
    // runner, thus while a start holds its lock the last list stands.
    std::mutex page_run_mutex;
    Session::PageRunTransition page_run_transition = Session::PageRunTransition::none;
    std::string page_run_failure;
    std::optional<RunReadout> page_run_readout;
    std::vector<RunEntry> page_run_entries;
    // The state of the run that the app's page waits for, as its loading surfaces read it, and for a failed run the
    // reason that each reader may have. `requested` marks a run that a press asked for and that the app did not attach to.
    struct PageRun {
        std::string state, failure;
        bool requested = false;
        std::optional<RunReadout> readout;
    };
    PageRun page_run(const RunState& attached_run);
    std::shared_ptr<const PageProject> page_project;   // what set_page_project() gave, on the session sequence
    std::string page_tabs_version;
    std::shared_ptr<const PageInk> page_ink;           // what set_page_ink() gave, with PageInk::taken, on the session sequence
    std::string page_ink_version;
    // The pen input of the pages (stroke_commands.cpp).
    struct PageStroke {
        std::uint64_t gesture = 0;
        std::size_t points = 0;
        bool open = false;
        PageInk::Taken taken;
    };
    std::map<std::string, PageStroke> page_strokes;    // by page of the present browser session
    std::string stroke_connection;
    std::shared_ptr<const StrokeInputs> stroke_inputs; // what the ink does not have yet, null for none
    std::uint64_t stroke_serial = 0;
    void add_stroke_input(StrokeInput input);
    void close_page_strokes(const std::string& except = {});
    // The ink for a window of the person that shows `instrument`, null when the app window shows another one.
    std::shared_ptr<const PageInk> ink_of(const std::string& instrument) const;
    std::map<std::string, LatePanels> late_panels;     // what set_late_panels() gave, on the session sequence
    bool app_evaluates = false;                        // what set_app_evaluates() gave, on the session sequence
    SessionOptions options;
    std::unique_ptr<caliper_workspace::WorkspaceLock> checkpoint_owner;
    std::unique_ptr<LoaderStore> store;
    std::shared_ptr<LoaderCatalogProvider> provider;
    std::shared_ptr<Catalog> catalog;
    DataSources sources;  // of the kinds the app serves
    std::unique_ptr<CommandJournal> journal;
    mutable std::mutex host_mutex;
    std::shared_ptr<SessionHost> host;
    std::unique_ptr<CommandRegistry> registry;
    std::unique_ptr<CommandQueue> queue;
    std::unique_ptr<CommandJobs> jobs;
    // The kept steps of the project, and the state of each instrument that the
    // session opened, by key. reset_instruments() selects the states of the open
    // blueprint and of the window, and it resets one when its blueprint changes.
    StepHistory history;
    std::map<std::string, std::shared_ptr<InstrumentState>> states;
    std::uint64_t parts = 0;                        // the instrument states made so far
    std::vector<std::string> ended_parts;           // of the states that ended since show_instruments()
    const std::shared_ptr<InstrumentState>& instrument_state(const std::string& key);
    static std::string working_key(const Document& d);
    std::string displayed_key(const Document& d) const;
    void move_instrument_state(const std::string& from, const std::string& to);
    void drop_instrument_state(const std::string& key);
    // The windows of the browser session, by connection and window ID, and the instrument that each one shows:
    // an ID, or empty for the instrument of the app window. A window ends when its held request closes without
    // an answer (`closed`), or with its browser session (keep_browser_windows()). No rule uses a time.
    struct BrowserWindow {
        std::string instrument;
        std::shared_ptr<const std::atomic<bool>> closed;
    };
    std::map<std::pair<std::string, std::string>, BrowserWindow> browser_windows;
    // The saved instruments that only browser windows show, by ID. select_browser_pages() makes them equal
    // to browser_windows, and it reads a saved file again after a change of the saved instruments.
    struct BrowserPage {
        std::shared_ptr<InstrumentState> state;
        std::shared_ptr<const Document> doc;
    };
    std::map<std::string, BrowserPage> browser_pages;
    bool saved_files_changed = false;
    Error load_saved(const std::string& instrument, std::shared_ptr<const Document>* doc);
    bool select_browser_pages(const std::string& app_key);
    bool reset_browser_pages(const std::shared_ptr<InstrumentState>& open);
    void end_closed_windows();
    // Each change of the saved instruments, with the depths that they request (rule G3).
    void saved_instruments_changed(std::map<std::string, std::int64_t> depths);
    // Each state that a window shows or edits, the one of the app window first.
    std::vector<std::shared_ptr<InstrumentState>> shown_states() const;
    // Gives the shown instruments to the step history, the one of the window first, and ends the
    // evaluations of the states that ended.
    void show_instruments();
    // Gives each shown instrument the cursor as it reads it.
    void share_cursor();
    // The states of the open blueprint and of the window. Both change on the drain
    // thread and under doc_mutex. Neither is null, and they differ only while a
    // staged draft of another instrument waits. A reader on another thread takes its
    // own reference under doc_mutex, because a removal can end a state meanwhile.
    std::shared_ptr<InstrumentState> working = instrument_state({}), window = working;

    mutable std::mutex doc_mutex;
    std::shared_ptr<Document> doc;
    void edit_document() {
        // A reader can release its snapshot on another thread. A reference count
        // of one does not order that last read before an edit.
        doc = std::make_shared<Document>(*doc);
    }
    bool history_pins_piece(const std::string& name, std::uint32_t version) const;
    std::uint64_t next_doc = 1;
    // The stacked previews, under doc_mutex, and the ids of the last ones that
    // expired, so that a late call learns why its preview is gone.
    std::map<std::string, PreviewEntry> previews;
    // A read can observe expiry before the next drain. The drain uses the time
    // of that read, because another preview can have a more recent use.
    std::optional<std::chrono::steady_clock::time_point> preview_sweep;
    std::deque<std::string> expired;
    std::uint64_t next_preview = 1;
    std::unique_ptr<SessionStateWriter> state_writer;
    bool checkpoint_dirty = false;
    void state_changed() { checkpoint_dirty = true; }
    void checkpoint();
    bool restore_state();
    void restore_preview(const nlohmann::json& item);
    bool check_saved_file(Document& document, bool refresh_bundled = false) const;
    static void report_state_problem(const std::function<void(const Error&)>& report, const char* code, const std::string& message);
    void state_problem(const char* code, const std::string& message) const {
        report_state_problem(options.on_state_problem, code, message);
    }
    std::map<std::string, double> last_elapsed;  // by loader id; touched only by handlers
    // Invocations from agent, mcp and api that the policy asked about because
    // they run a Python loader, keyed by their id, name and arguments; a
    // handler that finds its invocation here runs it with the approval the
    // person gave. Bounded, oldest first out.
    std::mutex python_mutex;
    std::deque<std::string> python_asked;
    // Review of blueprint edits: whether it is on for each origin, the edits parked
    // for review (by invocation key, with the document and the lines the
    // shown change removes and adds), oldest first out, and the review the
    // policy computed last, which the registry keeps with the parked call.
    struct Reviewed {
        std::string key;
        std::uint64_t doc = 0;
        std::string change;
    };
    std::array<std::atomic<bool>, 6> review_on{};  // by CommandOrigin
    std::deque<Reviewed> reviewed;
    std::pair<std::string, ApprovalContent> last_review;
    // Whether the newest piece.update moved a pin of the open blueprint. The journal's hook reads it.
    bool update_moved_pins = false;
    // Agent permissions (permissions.h), under perm_mutex: the saved modes
    // and rules, the chat's agent id, the rules of this session by principal,
    // and the note of the invocation the policy decided last, which the
    // registry asks for next.
    mutable std::mutex perm_mutex;
    mutable std::shared_ptr<const FramePermissions> permission_frame;
    std::shared_ptr<const FramePermissions> read_permissions() const;
    AgentPermissionsFile perms;
    AgentPermissionsFile saved;  // what the file holds, as last read or written
    std::string save_error;      // why the last save failed; "" after a successful one
    bool save_refused = false;   // the last save failed because the file had errors
    // What the person chose in this app and no save has written yet: always
    // written by the next save, whatever the file holds.
    bool pending_chat = false, pending_mcp = false;
    std::vector<AgentRule> pending_added, pending_revoked;
    // The permissions file's size, modification time and identity at the
    // last read or write, so that a changed file is noticed without a read.
    using FileStamp = AgentPermissionsStamp;
    FileStamp stamp;
    // A reload changed the modes, the rules or the problems since the last
    // refresh_permissions() said so.
    bool perm_reloaded = false;
    // The changes that other writers made (Session::permission_change()):
    // `seen` is the file as last read with no errors, or as this app wrote
    // it; `outside` collects each change from one such read to the next, and
    // a line leaves it only when the person saves that item in this app or
    // dismisses the notice. `outside_serial` takes a new value of the
    // process at open and at each move of either.
    AgentPermissionsFile seen;
    AgentPermissionsChange outside;
    std::uint64_t outside_serial = 0;
    std::string chat_agent;
    std::set<std::string> chat_session_rules;
    std::set<std::string> mcp_session_rules;
    // The modes, the saved rules and the rules of this session. A window action that leaves them equal changed nothing.
    std::tuple<AgentMode, AgentMode, std::vector<AgentRule>, std::set<std::string>, std::set<std::string>>
    permissions_in_force() const;
    std::vector<std::string> perm_problems;  // the error sentences that the reader kept
    std::size_t perm_errors = 0;             // every error of the file
    std::pair<std::string, ApprovalNote> last_note;
    std::mutex close_mutex;
    bool closed = false;

    struct MadeLoader {
        std::string id;
        std::string recipe;
        bool ran = false;
    };

    struct Content {
        bool applies = false;
        std::uint64_t doc = 0;
        std::string digest;
        nlohmann::json review;
    };

    // ---- shared helpers and app commands (session.cpp) ----
    std::shared_ptr<SessionHost> current_host() const;
    // The catalog as an instrument reads it. Without an ID, the open blueprint reads it.
    blueprint::SourceResolver resolver(const std::string& instrument = {}) const;
    std::string rel(const std::filesystem::path& p) const;
    std::filesystem::path ws() const;
    std::string blueprint_label() const;
    LoadedBlueprint load_blueprint_file(const std::string& rel_path, const blueprint::SourceResolver& res,
                                        std::string* raw_digest = nullptr) const;
    LoadedBlueprint load_instrument(const std::string& id, const blueprint::SourceResolver& res) const;
    void refuse_unresolved_pins(const blueprint::Blueprint& s);
    void bind_document_undo();
    void bind_loader_undo();
    void bind_instrument_undo();
    UndoRecord replace_document(Document next);
    UndoRecord change_blueprint(blueprint::Blueprint after, bool merging, std::size_t bytes = 0,
                                std::optional<bool> set_staged = std::nullopt,
                                CommandOrigin stage_origin = CommandOrigin::ui);
    static bool instrument_saved(const std::filesystem::path& root, const std::string& id);
    static std::string default_save_id(const std::filesystem::path& root, const Document& d);
    PanelData render_data(blueprint::Blueprint& s, const std::string& id);
    CommandOutput panel_render(const CommandContext& ctx);
    // page.snapshot (session_page_snapshot.cpp), with what it keeps between snapshots and the
    // panel notices of the instrument page (Session::note_page_command).
    CommandOutput page_snapshot(const CommandContext& ctx);
    ShownDocument shown_document();
    // The document and the state of `instrument` when a window shows it. An empty ID names the app window.
    ShownDocument shown_page(const std::string& instrument);
    void select_document(PageSnapshotCache& cache, const ShownDocument& shown);
    PageRead read_page(PageSnapshotCache& cache, const ShownDocument& shown, const PageCursor& page,
                       std::shared_ptr<PageInputs>& slots, const FrameGraph* graph = nullptr);
    // The frame snapshot (frame_snapshot.h): the reading of the shown instrument at the cursor of the
    // session, with what it keeps between frames, and the last published object. Session sequence only.
    std::shared_ptr<const FrameSnapshot> publish_frame();
    std::weak_ptr<PageUpdates> page_updates;
    void end_page_updates();
    std::shared_ptr<PageSnapshotCache> staged_pages;
    std::shared_ptr<PageInputs> staged_inputs;
    // Only the local preview.diff selects a page. Closing or replacing that
    // version releases the selection without extending the preview's idle period.
    std::weak_ptr<const blueprint::Blueprint> window_file;
    std::shared_ptr<InstrumentState> file;
    void close_window_file();
    std::weak_ptr<const Preview> window_preview;
    std::shared_ptr<PageSnapshotCache> preview_pages;
    std::shared_ptr<PageInputs> preview_inputs;
    std::shared_ptr<const PreviewPage> publish_preview(const ShownDocument& shown, const FrameGraph& graph);
    std::shared_ptr<const EvaluationFrame> evaluations_of(const PageRead& page);
    std::shared_ptr<const FrameSnapshot> published;
    // The last saved instrument that a reader asked for and that no window shows.
    std::shared_ptr<PageSnapshotCache> saved_pages;
    std::shared_ptr<PageInputs> saved_inputs;
    std::shared_ptr<const Document> saved_doc;
    CommandOutput run_cmd(const CommandContext& ctx);
    CommandOutput runner_cmd(const CommandContext& ctx);
    CommandOutput events_wait(const CommandContext& ctx);
    CommandOutput chat_cmd(const CommandContext& ctx);
    blueprint::Blueprint open_copy() const;
    CommandOutput piece_cmd(const CommandContext& ctx);
    CommandOutput piece_save(const CommandContext& ctx);
    CommandOutput resource_cmd(const CommandContext& ctx);
    CommandOutput program_cmd(const CommandContext& ctx);
    // The instrument on which an interactive command acts, with its blueprint, its values and its steps. An
    // empty ID names the open blueprint. An instrument that no window shows gives its kept values and no steps.
    struct CommandTarget {
        std::optional<std::string> instrument;
        std::optional<blueprint::Blueprint> blueprint;   // empty when nothing is open
        std::uint64_t document = 0;
        std::shared_ptr<InstrumentState> state;
        InstrumentHistory* history = nullptr;
        bool shown = false;
    };
    Error command_target(const std::string& instrument, CommandTarget* out);
    CommandOutput interactive_cmd(const CommandContext& ctx);
    CommandOutput stroke_input(const CommandContext& ctx);
    static ChainContext chain_context(const InstrumentHistory& history, const ShownValues& values);
    void reset_instruments();
    // The blueprint with what it reads as this instrument: its own evaluations, and its programs under
    // their IDs in the script.
    blueprint::Blueprint evaluation_blueprint(blueprint::Blueprint bp, const std::optional<std::string>& instrument,
                                              std::uint64_t document_id) const;
    CommandOutput interpretation_cmd(const CommandContext& ctx);
    CommandOutput intervene_cmd(const CommandContext& ctx);
    std::string open_instrument_id() const;
    void show_programs(const std::shared_ptr<InstrumentState>& open);
    void bind_all();

    // ---- catalog, data and loaders (session_catalog.cpp) ----
    static Error loader_save_error(Error e);
    struct LoaderWork;
    CommandOutput loader_job(const CommandContext&, CommandOutput (LoaderWork::*)(const CommandInvocation&), bool);
    static nlohmann::json run_outputs(const RunResult& r);
    CommandOutput catalog_list(const CommandContext& ctx);
    CommandOutput catalog_describe(const CommandContext& ctx);
    CommandOutput catalog_sample(const CommandContext& ctx);
    CommandOutput data_query(const CommandContext& ctx);
    static UndoRecord made_loaders_undo(std::vector<MadeLoader> made);
    CommandOutput data_import(const CommandContext& ctx);
    nlohmann::json loader_summary(const StoreWriter::LoaderGet& got,
                                  const std::map<std::string, std::vector<std::string>>& outputs);
    CommandOutput loader_list(const CommandContext& ctx);
    CommandOutput loader_describe(const CommandContext& ctx);
    CommandOutput loader_create(const CommandContext& ctx);
    CommandOutput loader_update(const CommandContext& ctx);
    CommandOutput loader_run(const CommandContext& ctx);
    CommandOutput loader_delete(const CommandContext& ctx);

    // ---- open blueprint, instruments and panel data (session_blueprint.cpp) ----
    CommandOutput no_open_blueprint();
    CommandOutput blueprint_new(const CommandContext& ctx);
    CommandOutput open_loaded(LoadedBlueprint loaded, nlohmann::json result);
    CommandOutput blueprint_open(const CommandContext& ctx);
    CommandOutput instrument_open(const CommandContext& ctx);
    Error view_blueprint(const std::string& instrument, const std::string& preview, blueprint::Blueprint* out);
    CommandOutput blueprint_get(const CommandContext& ctx);
    CommandOutput blueprint_validate(const CommandContext& ctx);
    CommandOutput blueprint_check(const CommandContext& ctx);
    CommandOutput finish_blueprint_check(CommandOutput host_out, const blueprint::Blueprint& s,
                                         nlohmann::json lint, bool schema_valid, bool checking_open,
                                         bool reveal, std::uint64_t checked_doc_id,
                                         const std::string& checked_toml, CommandOrigin origin);
    BlueprintEdit edit_blueprint(const blueprint::Blueprint& s, const std::string& name, nlohmann::json& args);
    Error use_own_program_ids(nlohmann::json& args) const;
    CommandOutput blueprint_edit(const CommandContext& ctx);
    CommandOutput provenance_approve(const CommandContext& ctx);
    CommandOutput instrument_save(const CommandContext& ctx);
    CommandOutput instrument_file_command(const CommandContext& ctx);
    CommandOutput instrument_list(const CommandContext& ctx);
    CommandOutput panel_data(const CommandContext& ctx);

    // ---- review of blueprint edits and stacked previews (session_preview.cpp) ----
    // The open blueprint after an invocation that changes it, with what its review shows beside the
    // blueprint: the warnings and the diffs of the files that the invocation writes.
    struct ProposedEdit {
        blueprint::Blueprint after;
        nlohmann::json warnings;
        std::string files_diff;
    };
    bool review_for(CommandOrigin o) const;
    static std::string change_lines(const std::string& before, const std::string& after);
    std::optional<ProposedEdit> proposed_edit(const CommandInvocation& inv);
    nlohmann::json review_of(const CommandInvocation& inv);
    ApprovalContent parked_review(const CommandInvocation& inv);
    std::optional<Reviewed> take_reviewed(const CommandInvocation& inv);
    Error reviewed_conflict(const Reviewed& shown, const Error& failed, const blueprint::Blueprint& after) const;
    CommandOutput review_status(const CommandContext& ctx);
    CommandOutput approval_cancel(const CommandContext& ctx);
    CommandOutput approval_result(const CommandContext& ctx);
    CommandOutput approval_decide(const CommandContext& ctx);
    std::chrono::steady_clock::time_point preview_now() const;
    // Take the two immutable versions together. Only the drain rebases or removes a preview.
    Error read_preview(std::string_view id, std::shared_ptr<const Preview>& view,
                       std::shared_ptr<const Document>& document);
    void sweep_previews(std::chrono::steady_clock::time_point now);
    Error find_preview(const std::string& id, const std::string& where, PreviewEntry** out);
    void refresh_previews();
    Error refresh_preview(Preview& p);
    Error use_preview(const std::string& id, const std::string& where, const Preview** out);
    Error check_scope(const Preview& p, const std::string& name, const nlohmann::json& args) const;
    CommandOutput preview_edit(const CommandContext& ctx, bool dry);
    static nlohmann::json scope_json(const std::string& id);
    CommandOutput preview_begin(const CommandContext& ctx);
    CommandOutput preview_diff(const CommandContext& ctx);
    CommandOutput preview_commit(const CommandContext& ctx);
    CommandOutput preview_discard(const CommandContext& ctx);

    // ---- content-bound approvals and agent permissions (session_permissions.cpp) ----
    static bool replaces_document(const std::string& name);
    static bool manages_instrument(const std::string& name);
    Content content_of(const CommandInvocation& inv);
    nlohmann::json bind_content(const CommandInvocation& inv);
    static std::string invocation_key(const CommandInvocation& inv);
    static bool is_python(const Loader& l);
    static bool starts_run(const std::string& name);
    std::optional<std::string> started_library(const CommandInvocation& inv) const;
    bool starts_shipped(const CommandInvocation& inv) const;
    bool runs_python(const CommandInvocation& inv);
    bool python_approved(const CommandInvocation& inv);
    bool is_bound(const std::string& key);
    bool offers_rules(const CommandInvocation& parked);
    std::shared_ptr<const FrameApprovals> read_approvals();
    bool python_pending(const std::string& key);
    std::string rule_agent(AgentPrincipal who) const;
    AgentMode mode_of(AgentPrincipal who) const;
    FileStamp file_stamp() const;
    void load_perms();
    bool reload_if_changed();
    void see_file(const AgentPermissionsFile& file);
    void know_own_save(const AgentPermissionsFile& written);
    Error failed_save(Error e);
    Error save_perms();
    ApprovalDecision policy(const CommandDescriptor& d, const CommandInvocation& inv);
    ApprovalNote note_of(const CommandInvocation& inv);
    ApprovalDecision base_policy(const CommandDescriptor& d, const CommandInvocation& inv);
};

}  // namespace caliper_builder
