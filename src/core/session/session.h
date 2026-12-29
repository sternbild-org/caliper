#pragma once
// Session: the headless object that binds the builder libraries for one
// workspace, which the app will own after the wiring
// (design/builder-session.md).
//
// Session::open() opens a workspace folder (sprint 3 contracts, section 2):
// the LoaderStore and its workspace.duckdb, a Catalog with the loader outputs'
// provider, the command journal at journal/commands.jsonl, a CommandRegistry
// that holds the whole descriptor table, and a CommandQueue over it. It binds
// a handler for every command that needs no window: catalog.*, data.*,
// loader.*, blueprint.*, source.*, panel.create, panel.patch, panel.remove,
// layout.*, preview.*, instrument.*, review.status (the history commands come
// with the registry).
// app.info, app.instruments, app.launch, panel.render and capture.frame stay
// unbound until set_host() gives a SessionHost, which the app implements.
//
// The open blueprint. At most one blueprint is open; the blueprint, source, panel and layout
// commands edit it. Every edit is validated with a SourceResolver that asks
// the catalog, and an edit that leaves the blueprint with an error is refused with
// the validator's code, so the open blueprint is valid after every command. Each
// edit returns the validator's warnings and the change as a unified diff of
// the canonical TOML (`diff`), and takes `dry_run` to return them without
// applying. A dry run, refused or not, and an edit that leaves the blueprint as it
// was report no effect (CommandOutput::no_effect), so they file no undo step,
// keep the redo stack and write no journal line. Each edit has a data record that restores the blueprint
// as it was, after checking that the open blueprint is still the document the
// command changed (history.conflict otherwise).
//
// Stacked previews. preview.begin makes a preview of the open blueprint: an id, a
// scratch copy (the shadow) that starts equal to the open blueprint, and the stack
// of edits made on it. An edit of the open blueprint whose invocation names the
// preview (CommandInvocation::preview, the header X-Caliper-Preview) applies
// to the shadow instead, validated as a real edit, and reports no effect, so
// it never reaches the journal or the history; with dry_run it is only
// checked against the shadow. blueprint.get, blueprint.validate, panel.render and
// resolve() read the shadow when they name the preview, and any other command
// that mutates is refused with preview.not_previewable. A preview is always
// the open blueprint with its stack applied. The drain reapplies the stack
// before it publishes the document and preview together.
// An edit that no longer applies answers history.conflict, as does a
// preview begun on a blueprint that is no longer open. preview.diff gives the
// stacked diff; preview.commit, from the ui and builder origins only
// (preview.not_allowed otherwise), applies the stack to the open blueprint as the
// registry's follow-ups, one undo step whose group is the preview's id;
// preview.discard drops it without a trace. A preview scoped to a panel or a
// source takes only edits of that target, of the sources a target panel binds
// (through `from` too) and of the items the preview added
// (preview.out_of_scope). PreviewLimits bounds the previews open at once,
// the edits and bytes of one, and its idle time, after which it is dropped
// (preview.expired).
//
// Review. With review on for an origin (ReviewSettings: agent and mcp by
// default, settable per origin), an edit of the open blueprint from that origin
// that would change it does not run at once: the policy asks, and the parked
// invocation carries its review, {"diff", "warnings"}, the unified diff of
// the canonical TOML before and after and the validator's warnings
// (PendingApproval::review). The diff of a piece.update goes on with the files
// of the piece, and a piece command has the warnings of its checks. A dry run,
// an edit that names a preview, one that would fail validation and one that
// would leave the open blueprint as it is run at once.
// When the person approves, the edit is made again on the open blueprint as it is
// then, and it runs only when the change it makes is the change that was shown
// (the same lines removed and added, wherever they now are); otherwise, or
// when another blueprint was opened meanwhile, it answers history.conflict. Each
// edit is reviewed on its own; a held call answers before the agent sends its
// next edit, so each diff is against the blueprint the earlier approvals left. A
// stacked review of several edits is a preview. review.status tells a caller
// which of its commands wait for the person.
//
// Paths. A path outside the workspace is accepted by data.import,
// loader.create and loader.update only from the ui and builder origins, which
// stand for a file the person dropped or named, and is then granted; from
// agent, mcp and api it is refused with loader.path_refused unless an earlier
// grant already covers it, so an agent cannot widen what loaders may read.
//
// Approval. The session's policy is the default policy of the command layer,
// with the review above and two rules that look at the invocation itself:
// - Running a Python loader's script (loader.run of a Python loader, or
//   loader.create or loader.update of one with run set) asks for every origin
//   but ui and builder, each time. The handler passes RunOptions::allow_python
//   to the store only for ui and builder, or for an invocation that the policy
//   asked about and the person approved; a redo never runs a script.
// - instrument.save from agent, mcp or api asks only when it would overwrite a
//   saved instrument, since writing a new one destroys nothing.
// - run.start and run.fork (runner_commands.h) start a managed run, which runs
//   Python code: they ask for every origin, ui and builder too, and no rule
//   removes their card; only Allow all of a governed agent, and a request
//   that their handler refuses anyway, go through without one.
//
// Agent permissions (permissions.h). The policy above is the Ask mode. The
// side chat's agent (origin agent, client "chat") and caliper-mcp's clients
// (origin mcp) each have a mode, and rules for this session and saved ones,
// applied after it: Read only refuses what would change something, and an
// invocation the policy would ask about may run without a card under Accept
// edits (an edit of the open blueprint), Allow all or a rule, unless its approval
// is bound to content (a data-loss card); a rule never covers a Python run.
// What a mode or rule allowed is journaled with "allowed_by". Modes and rules
// change only through the functions below, which the app's own UI calls, and
// through the person's edits of SessionOptions::permissions_file, which the
// session reloads when the file changes on disk; no command reads or sets
// them. The modes and the saved rules are kept in that file when it is given.
//
// Threads. CommandQueue owns command execution. Any thread can read the
// open blueprint. preview() and resolve() take immutable versions under
// the session lock and read them after unlock. No function here throws.
#include <core/catalog/catalog.h>
#include <core/commands/journal.h>
#include <core/commands/permissions.h>
#include <core/commands/queue.h>
#include <core/commands/registry.h>
#include <core/error.h>
#include <core/loaders/store.h>
#include <core/session/chat_control.h>
#include <core/session/events.h>
#include <core/session/history.h>
#include <core/session/frame_snapshot.h>
#include <core/session/page_snapshot.h>
#include <core/session/program_host.h>
#include <core/session/resolve.h>
#include <core/session/run_control.h>
#include <core/session/runner_commands.h>
#include <core/session/values.h>
#include <core/blueprint/blueprint.h>
#include "core/blueprint/luau_checks.h"
#include <core/blueprint/validate.h>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_builder {

// Bounds on scripted gesture replay in blueprint.check (registry/limits.toml).
inline constexpr std::size_t kBlueprintCheckGesturesMax = 64;
inline constexpr int kBlueprintCheckGestureDragFramesMax = 32;
inline constexpr int kBlueprintCheckGestureSettleFramesDefault = 60;
inline constexpr int kBlueprintCheckGestureSettleFramesMax = 240;

// One scripted input step replayed offscreen by blueprint.check.
struct BlueprintGestureStep {
    std::string op;  // move | down | up | click | drag | wheel | key | wait | settle
    std::optional<double> x;
    std::optional<double> y;
    std::optional<double> x2;
    std::optional<double> y2;
    std::string panel;
    std::optional<double> fx;
    std::optional<double> fy;
    std::optional<double> fx2;
    std::optional<double> fy2;
    int button = 0;  // 0 left, 1 right, 2 middle
    double wheel_x = 0.0;
    double wheel_y = 0.0;
    std::string key;
    int frames = 0;  // 0 => default (4 for drag, 1 for wait, 60 for settle)
    double dt = 1.0 / 60.0;
    bool expect_linked_change = false;
};

// Optional gesture replay inputs and non-mutating session clones for SessionHost::check_blueprint.
struct BlueprintCheckOptions {
    std::vector<BlueprintGestureStep> gestures;
    std::vector<std::pair<int, int>> sizes;
    bool check_bad_data = false;
    // Unbaked blueprint (preserving { state = ... } and { selection = ... } references).
    const blueprint::Blueprint* raw_blueprint = nullptr;
    // Isolated non-mutating clones of the session's current values and step history.
    std::shared_ptr<ValueStore> replay_values;
    std::shared_ptr<StepHistory> replay_history;
    // Non-mutating panel resolver & generation probe over the session's store/DataSources.
    std::function<PanelData(const blueprint::Blueprint&, std::string_view, const ChainContext&)> resolve_panel;
    std::function<std::uint64_t(const blueprint::Blueprint&, std::string_view, const ChainContext&)> panel_generation;
};

// The commands that need the running app. The app implements this interface
// and gives it to Session::set_host(), which binds the five commands to it.
// Each function runs on the thread that runs the command (the frame thread in
// the app) and returns the command's result, as its descriptor in the table
// describes it, or its error. A function must not throw.
class SessionHost {
public:
    virtual ~SessionHost() = default;
    virtual CommandOutput app_info() = 0;
    virtual CommandOutput app_instruments() = 0;
    virtual CommandOutput app_launch(const std::string& id) = 0;
    virtual CommandOutput app_detach(const std::string& attachment);
    // The press of the person on the tab of an instrument, and the answer to "Save changes to <name>?" (page_tab.h).
    virtual CommandOutput app_open_tab(const std::string& id);
    virtual CommandOutput app_decide_save(const std::string& question, SaveAnswer answer);
    virtual CommandOutput app_stop_instrument(const std::string& id);
    // The same with the origin of the app.launch that asked, so that what the
    // launch does in the workspace (an instrument's instrument.open) is sent from
    // that origin and reviewed as that origin's own command would be. The
    // default ignores the origin.
    virtual CommandOutput app_launch(const std::string& id, CommandOrigin origin) {
        (void)origin;
        return app_launch(id);
    }
    // The session passes the full invocation so a deferred open keeps its turn and client.
    virtual CommandOutput app_launch(const std::string& id, const CommandInvocation& invocation) {
        return app_launch(id, invocation.origin);
    }
    // The library file whose native code app.launch of `id` would start now,
    // for the approval policy and the card. None when that launch starts no
    // code: a blueprint, an instrument that is already open, or a status that
    // the app refuses. The default names no file and still says that code
    // starts, thus a host that does not answer keeps the card.
    virtual std::optional<std::string> started_library(const std::string& id) {
        (void)id;
        return std::string();
    }
    // Whether this script with these arguments is the run of the open demo that the app shipped, and the file is
    // unchanged. The page of the person starts that run as the app window does (RunStartRequest::shipped). The
    // default knows no demo.
    virtual bool shipped_run(const std::string& script, const std::vector<std::string>& args) {
        (void)script;
        (void)args;
        return false;
    }
    // Draws one panel of the open blueprint off screen. The session has found the
    // panel and resolved its data; the host draws `data` and answers
    // {"png_base64", "width", "height"} or panel.render_failed. When `data`
    // carries a resolve error, such as resolve.unavailable for a source the
    // app serves, the host draws the panel in that state.
    virtual CommandOutput render_panel(const blueprint::Blueprint& blueprint, const PanelData& data, int width, int height) = 0;
    // Renders every panel of `blueprint` off screen at its exact layout rectangle
    // inside `width x height` and returns the host check payload (panels, timings,
    // runtime/source/layout telemetry, and host lint entries). The default answers
    // command.not_available.
    virtual CommandOutput check_blueprint(const blueprint::Blueprint& blueprint, const std::vector<PanelData>& panels,
                                          int width, int height);
    // Same as above with optional offscreen gesture replay and isolated session state.
    virtual CommandOutput check_blueprint(const blueprint::Blueprint& blueprint, const std::vector<PanelData>& panels,
                                          int width, int height, const BlueprintCheckOptions& options);
    virtual CommandOutput capture_frame() = 0;
    // camera.get and camera.set of a scene panel, which need the app's view
    // (design/instrument-interface.md, Starting Camera and Saved Views), with
    // the command's name and arguments. camera.save asks camera.get here
    // for the orbit it saves. The default answers command.not_implemented.
    virtual CommandOutput camera_command(const std::string& name, const nlohmann::json& args);
};

// The names of the commands that SessionHost serves.
const std::vector<std::string>& session_host_commands();

// Which origins' edits of the open blueprint wait for the person's review. The
// side chat, the widget agent and outside agents are reviewed by default; the
// person's own UI, the builder and programs over Caliper API are not.
struct ReviewSettings {
    bool ui = false;
    bool builder = false;
    bool agent = true;
    bool mcp = true;
    bool api = false;

    bool on(CommandOrigin origin) const {
        switch (origin) {
            case CommandOrigin::ui: return ui;
            case CommandOrigin::builder: return builder;
            case CommandOrigin::agent: return agent;
            case CommandOrigin::mcp: return mcp;
            case CommandOrigin::api: return api;
            case CommandOrigin::viewer: return false;  // it only reads
        }
        return true;
    }
    void set(CommandOrigin origin, bool value) {
        switch (origin) {
            case CommandOrigin::ui: ui = value; break;
            case CommandOrigin::builder: builder = value; break;
            case CommandOrigin::agent: agent = value; break;
            case CommandOrigin::mcp: mcp = value; break;
            case CommandOrigin::api: api = value; break;
            case CommandOrigin::viewer: break;
        }
    }
};

// The bounds of stacked previews.
struct PreviewLimits {
    std::size_t max_previews = 16;                  // open at once (preview.too_many)
    std::size_t max_edits = 64;                     // stacked on one preview (preview.too_many_edits)
    std::size_t max_bytes = std::size_t(4) << 20;   // the arguments of one preview's edits as JSON (preview.too_large)
    std::chrono::milliseconds idle{30 * 60 * 1000};  // dropped after this long without use (preview.expired)
    std::function<std::chrono::steady_clock::time_point()> now;  // for the idle time; tests set it
};

struct SessionOptions {
    // Runs the worker legs of the command jobs. Empty means the one worker
    // thread of the session. A test gives a manual worker, so that it runs
    // each leg at the point that its interleaving needs.
    std::function<void(std::function<void()>)> job_worker;
    StoreOptions store;
    JournalOptions journal;
    RegistryOptions registry;
    CommandQueue::Options queue;
    ResolveLimits resolve;
    PreviewLimits preview;
    ReviewSettings review;
    bool scope_instrument_evaluations = false;
    // The saved agent permissions (permissions.h): agent-permissions.json in
    // the app-data folder. Empty: modes and rules live in memory only.
    std::string permissions_file;
    // Other settings files that set what an agent may do, which no command
    // may write, replace or remove, as permissions_file (loaders/paths.h,
    // protect_file()).
    std::vector<std::string> protected_files;
    // Called when blueprint.check promotes a staged blueprint onto the live
    // display, with the origin that staged or revealed it.
    std::function<void(CommandOrigin)> on_blueprint_revealed;
    // Signals a change to the catalog, including a partially completed rename.
    std::function<void()> on_instruments_changed;
    // Reports a saved instrument warning to the activity log. Headless sessions use stderr.
    std::function<void(const std::string&)> on_instrument_warning;
    // Receives recovery and background write errors. The callback may run on the writer thread.
    std::function<void(const Error&)> on_state_problem;
    // Called after the manifest temporary file closes and before its atomic rename.
    std::function<void()> before_checkpoint_publish;
    // The host can start jobs before it opens the workspace. Adopt that
    // workspace's ring so those events and later commands share a sequence.
    std::shared_ptr<EventRing> events;
};

// A rule's reach when the person answers a card: this session, or saved.
enum class RuleScope { session, saved };

// The errors of the agent permissions file in brief: how many, and the first.
struct PermissionErrors {
    std::size_t count = 0;
    std::string first;  // "" without errors
};

// The rules of the permissions file for commands that can start code,
// which never apply (rule_runs_code()): how many, and the first.
struct PermissionCodeRules {
    std::size_t count = 0;
    AgentRule first;
};

// The node editor shares the page values and catalog. These are the
// additional observations of the graph and the window's activity indicator.
struct EvaluationFrame;
struct FrameGraph {
    std::string run;
    CursorState cursor;
    std::size_t kept_steps = 0;
    std::optional<std::int64_t> last_step;
    std::map<std::string, std::int64_t> latest;
    std::shared_ptr<const EvaluationFrame> evaluations;
    std::vector<KeptSource> sources;
    std::vector<ProgramStatus> programs, draws;
};

struct FrameApprovals {
    std::shared_ptr<const ApprovalList> list;
    struct Review {
        bool rules = false;
        std::string script;
    };
    std::map<std::string, Review> reviews;
    // The cards of each browser session of the person, by connection.
    std::map<std::string, std::shared_ptr<const PageApprovals>> pages;
    std::shared_ptr<const PageApprovals> page(const std::string& connection) const {
        const auto it = pages.find(connection);
        return it == pages.end() ? nullptr : it->second;
    }
};

// The status bar, settings and chat read one revision of the permissions.
struct FramePermissions {
    AgentPermissionsFile active;
    AgentMode saved_chat = AgentMode::ask, saved_mcp = AgentMode::ask;
    PermissionErrors errors;
    PermissionCodeRules code_rules;
    std::string save_error;
    AgentPermissionsChange change;
    std::uint64_t serial = 0;

    AgentMode agent_mode(AgentPrincipal who) const {
        return who == AgentPrincipal::chat ? active.chat : who == AgentPrincipal::mcp ? active.mcp : AgentMode::ask;
    }
    AgentMode saved_agent_mode(AgentPrincipal who) const {
        return who == AgentPrincipal::chat ? saved_chat : who == AgentPrincipal::mcp ? saved_mcp : AgentMode::ask;
    }
};

// Default image size for panel.render and the initial orbit of a staged scene.
inline constexpr int kPanelRenderWidth = 800;
inline constexpr int kPanelRenderHeight = 500;

// The open blueprint as the app reads it.
struct OpenBlueprint {
    blueprint::Blueprint blueprint;
    std::optional<std::string> id;    // saved instrument id under instruments/<id>/; empty when unsaved or unassociated
    std::optional<std::string> path;  // relative to the workspace; empty when never saved
    bool dirty = true;                // changed since it was opened or saved
    std::string text;                 // its canonical TOML
    std::uint64_t document_id = 0;    // the session's identity for this document
};

// A stacked preview as the app draws it in place.
struct PreviewState {
    Error error;         // blueprint.no_open_blueprint, preview.not_found, preview.expired, history.conflict
    std::string id;
    OpenBlueprint blueprint;       // the open blueprint with every edit of the preview applied
    std::size_t edits = 0;
    std::string panel;   // the panel it is scoped to, or empty
    std::string source;  // the source it is scoped to, or empty
};

class Session {
public:
    struct Open {
        Error error;
        std::unique_ptr<Session> session;
    };
    // Opens the workspace folder, creating it and its layout when missing.
    static Open open(LuauChecks checks, const std::string& workspace, SessionOptions options = {});

    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // The canonical path of the workspace folder.
    const std::string& workspace() const;

    CommandRegistry& registry();
    CommandQueue& queue();
    enum class WindowAction { set_mode, add_rule, remove_rule, run, attach, home, show, clear_jobs };
    // A local window supplies the work itself. A caller with a command name cannot invoke it.
    // A rule carries its approval ID. A stream carries the link only in memory.
    std::future<CommandResult> submit_window_action(WindowAction action, std::function<Error()> apply,
                                                     std::string detail = {});
    LoaderStore& store();
    Catalog& catalog();

    // Synchronous queue call for the drain owner or a client of a headless server.
    CommandResult invoke(CommandInvocation invocation);
    // Only a headless drain owner can wait here. It services queue replies
    // while a script needs a job result for its next command.
    CommandResult follow_job(CommandResult receipt);
    bool has_command_jobs() const;
    // True while an undo or a redo runs as a job. The history does not move
    // for another caller until the end of that job.
    bool history_job_open() const;
    // Queue the Jobs tray request. Active jobs keep their records.
    void request_clear_finished_jobs();

    // Attach and detach hosts on the session thread. Setup precedes the first drain.
    // Binds app.info, app.instruments, app.launch, panel.render and capture.frame
    // to the host, or leaves them unbound (command.not_bound) for null.
    void set_host(std::shared_ptr<SessionHost> host);

    // The running script's controls, which run.state, run.set_param,
    // run.action and run.pause act through (run_control.h). The app gives its
    // own and takes it back with null before it destroys it; without one the
    // four commands answer command.not_available.
    void set_run_control(RunControl* control);
    RunControl* run_control() const;

    // The app's model runner, which run.list, run.start, run.fork, run.stop
    // and run.logs act through, and which gives the run commands their
    // argument `run` (runner_commands.h, design/hosted-runs.md). The app gives
    // its own and takes it back with null before it destroys it; without one
    // the five commands answer command.not_available.
    void set_model_runner(ModelRunner* runner);
    ModelRunner* model_runner() const;

    // The side chat's conversation, which chat.get, chat.send, chat.cancel
    // and chat.answer act through (chat_control.h). The app gives its chat
    // pane's and takes it back with null before it destroys it; without one
    // the four commands answer command.not_available.
    void set_chat_control(ChatControl* control);

    // The hosts of the shown instruments' GPU programs (in the attached script) and of the
    // draw halves of the open blueprint's pieces (in the viewer), which program.status reads.
    // The session gives the shown instruments to the program host after each change of them
    // (program_host.h, design/gpu-programs.md). The app gives its own and takes
    // them back with null before it destroys them; without them program.status
    // reports host none.
    void set_program_host(ProgramHost* host);
    ProgramHost* program_host() const;
    void set_draw_host(DrawStatusHost* host);
    // The frame snapshot (frame_snapshot.h, design: Frame Snapshot). publish_frame() makes the snapshot
    // of the state after the commands that the session applied so far, and gives the last object again
    // when nothing changed. The app calls it one time in each frame, after the drain and before the
    // draw. page.snapshot calls it too, thus a host without frames publishes when a client reads.
    // frame_snapshot() gives the last published object, or null before the first one. Both run on the
    // session sequence. The object is immutable, and a holder on any thread can read it.
    // Only the app supplies playback time. Another reader cannot advance the clock.
    std::shared_ptr<const FrameSnapshot> publish_frame(double playback_seconds = 0);
    std::shared_ptr<const FrameSnapshot> frame_snapshot() const;
    // The window owns the file until it leaves the page. The session resolves
    // its panels beside the open instrument without a change to the document.
    void show_window_file(std::weak_ptr<const blueprint::Blueprint> file);
    // A window reads the publication. A headless owner without a frame loop publishes on demand.
    std::shared_ptr<const FrameSnapshot> window_frame();
    // The browser session shows its own windows beside the app window (page.snapshot with `window`). Its owner
    // gives the connection of the present browser session in each frame, or an empty text without one. The
    // windows of each other connection end. has_browser_window() tells whether one shows an instrument.
    void keep_browser_windows(const std::string& connection);
    bool has_browser_window() const;
    // Navigation needs the title before the live catalog update. It prepares only
    // the document part of the next frame, without a publication or a panel read.
    std::shared_ptr<const PageBlueprint> page_blueprint();
    // The run that the app's page waits for, where no run reports it: not started, starting, or ended before the app
    // attached to it. `failure` is why that run failed (RunFailure::shared), and empty when it ended with no error.
    // `readout` is what the run bar of the app window shows in the next frame, and the snapshot gives it to each window.
    // Each frame raises its step to the newest kept step of that frame.
    enum class PageRunTransition { none, not_started, starting, failed };
    void set_page_run_transition(PageRunTransition transition, std::string failure = {},
                                 std::optional<RunReadout> readout = {});
    // The panels of each shown instrument whose source is behind the run, by instrument ID and panel ID. The app gives
    // them before each publication (AliveHost::late_panels()).
    void set_late_panels(std::map<std::string, LatePanels> late);
    // The app window draws the panels of its instrument, thus its pieces can evaluate (PageFrame::app_evaluates). The app
    // gives it before each publication. It is false on Home and while Build shows the graph.
    void set_app_evaluates(bool evaluates);
    // What the bars of the app window say about the project. The frame loop of the app gives it before each publication,
    // and the snapshot gives it to each window of the person.
    void set_page_project(PageProject project);
    // The ink of the pad that the app window shows, none while it shows no pad. The app gives it after each draw, and the
    // snapshot gives it to each window of the person. The session drops the pen input that this ink has.
    void set_page_ink(std::optional<PageInk> ink);
    // The final reply of a piece command sets or clears its panel notice. A piece can write a value in each
    // draw, thus a successful `piece_write` clears only a refusal of the same command.
    void note_page_command(const std::string& panel, const std::string& command, const Error& error,
                           bool piece_write = false);
    DrawStatusHost* draw_host() const;

    // Reconcile a newly attached host on the frame thread.
    void reconcile_hosts();

    // The ring of events that events.wait reads (events.h). The session feeds
    // it the blueprint and approval events from its journal; the app pushes the
    // picks, selections, control changes and run changes. It lives as long as
    // the session.
    EventRing& events();
    // The frame calls this after the drain. A new cursor starts with a
    // snapshot because a decision can precede the first frame of a pane.
    std::optional<CommandResult> follow_approval(const std::string& id, std::optional<std::uint64_t>& cursor);
    // The current values of controls, state, picks and the cursor of the open
    // instrument, and the kept steps (design/instrument-interface.md). Each
    // instrument has its own values, thus a caller takes the reference again
    // after the open blueprint changed. The app's blueprint runtime reads them
    // on the frame thread and the live catalog appends steps.
    ValueStore& values();
    StepHistorySource& open_history();   // the kept steps as the open instrument reads them
    StepHistory& history();              // the kept steps of the run, and the reads of the app window

    // Turns the review of blueprint edits on or off for one origin, from the
    // app's settings; it holds from the next invocation the policy sees.
    void set_review(CommandOrigin origin, bool on);
    ReviewSettings review() const;

    // ---- agent permissions: the app's own UI only (see above)
    // The mode of the side chat's agent or of mcp clients.
    AgentMode agent_mode(AgentPrincipal who) const;
    // The session reports the initial state before the first frame.
    std::shared_ptr<const FramePermissions> permission_snapshot() const;
    // Sets it and saves it, Allow all as any other mode: it holds, across
    // launches, until the person sets another. Allow all takes effect only
    // after a successful save. Another mode takes effect at once, also when
    // its save fails; the error is returned and permission_save_error() keeps
    // it until a later save succeeds. A file with errors (permission_problems())
    // fails every save with permissions.read_failed and stays as it is.
    Error set_agent_mode(AgentPrincipal who, AgentMode mode);
    // The mode that the permissions file holds, as the session last read or
    // wrote it; after a failed save it differs from agent_mode().
    AgentMode saved_agent_mode(AgentPrincipal who) const;
    // Why the last save of the permissions failed; "" after a successful one,
    // and after a reload that finds the errors that refused it fixed.
    // Each save reads the file again and changes only what this session
    // changed, so a second app's change or the person's edit stays, and
    // memory then holds what the file holds.
    std::string permission_save_error() const;
    // The side chat's agent id, whose saved rules apply to the chat ("" for
    // none). The chat calls it when its agent starts.
    void set_chat_agent(const std::string& agent_id);
    // The chat's agent ended: the chat's session rules go; its mode stays.
    // Its pending approvals stay on their cards until they are decided or
    // their wait runs out, as before.
    void end_chat_session();
    // Whether a card of this parked invocation offers the rules: a governed
    // agent's command that may be allowed always, not bound to content and
    // not running a Python loader.
    bool approval_offers_rules(const CommandInvocation& parked) const;
    // Adds the rule a card's answer gives for the parked invocation's own
    // command and agent, before the app approves it; the saved scope writes
    // the file, and its rule holds only once the save succeeds: a failed save
    // adds no rule and returns its error. permissions.no_rule when the card
    // offers none.
    Error allow_always(const CommandInvocation& parked, RuleScope scope);
    std::vector<AgentRule> saved_agent_rules() const;
    // Removes a saved rule and writes the file. permissions.changed when there is no such rule. After a failed save
    // the rule stays removed in this session, and the answer is the error of the save.
    Error revoke_agent_rule(const AgentRule& rule);
    // The chat's agent id (set_chat_agent()), or "".
    std::string chat_agent() const;
    // The errors of the permissions file, one sentence each in the reader's
    // order, for the first 4096 (permissions.h): set at open and at each
    // reload, and cleared by a successful save. While there are any, the file
    // grants nothing.
    std::vector<std::string> permission_problems() const;
    // How many errors the file has, and the first, without a copy of the list.
    PermissionErrors permission_errors() const;
    // Reads the permissions file again when it changed on disk since the last
    // read or write (its size, modification time, identity, permission bits
    // and owner), as the policy also does before each governed decision.
    // Memory then holds the file's modes, rules and errors, with what the
    // person chose in this app and no save wrote yet on top; the rules of
    // this session stay. True once after each reload, on any thread, that
    // changed the modes, the rules or the errors. It never waits: while
    // another thread holds the permissions, it returns false and the next
    // call checks again. The app calls it once per frame.
    bool refresh_permissions();
    // What other writers changed in the permissions file since the
    // workspace opened, and the person has not dismissed: another app, a
    // script, an agent with file access or a hand edit. Each change from one
    // read with no errors to the next joins it, so that a change undone
    // before the person acts still shows; a file with errors changes nothing
    // here. A line leaves only when the person saves that item in this app
    // (a Revoke of the rule, a new choice of the mode) or dismisses the
    // notice. modes_held and added_held say which lines the file still
    // holds. Empty when there is nothing to show.
    AgentPermissionsChange permission_change() const;
    // Changes each time permission_change() may give another value, so that
    // the app reads the change again only then.
    std::uint64_t permission_change_serial() const;
    // The person has seen the changes: the notice empties.
    void dismiss_permission_change();
    // The rules that the file holds for commands that can start code.
    PermissionCodeRules permission_code_rules() const;

    // The open blueprint, or nothing.
    std::optional<OpenBlueprint> open_blueprint() const;

    // Whether the open blueprint is currently held staged offscreen until
    // blueprint.check passes cleanly.
    bool open_blueprint_staged() const;

    // A camera command and panel.render resolve the same staged scene on the frame thread.
    struct StagedScene {
        blueprint::Panel panel;
        PanelData data;
        std::uint64_t document_id = 0;
    };
    std::optional<StagedScene> staged_scene(const std::string& panel);
    bool set_staged_orbit(std::uint64_t document_id, const std::string& panel, blueprint::SavedView orbit);

    // The blueprint currently shown on the live display: open_blueprint() when
    // not staged, the previously displayed blueprint when a staged update is
    // pending, or empty when a new blueprint is staged before first display.
    std::optional<OpenBlueprint> displayed_open_blueprint() const;

    // Records the person's review approval of a foreign blueprint piece
    // (`target` = "program:<id>", `sha256` = 64 lowercase hex digits or
    // "sha256:<64-hex>") into `provenance.reviewed` as an undoable edit.
    Error approve_foreign_piece(const std::string& target, const std::string& sha256);
    std::future<CommandResult> submit_approve_foreign_piece(const std::string& target, const std::string& sha256);

    // The resolver that the edits validate with: what the catalog knows of a
    // catalog id.
    blueprint::SourceResolver source_resolver() const;

    // The data of one panel of the open blueprint (resolve.h); blueprint.no_open_blueprint
    // when no blueprint is open. With `preview`, the panel of that preview, which
    // the app draws in place (preview.not_found, preview.expired,
    // history.conflict); reading a preview counts as using it.
    PanelData resolve(std::string_view panel_id, std::string_view preview = {}) const;

    // The data of one panel of the currently displayed blueprint (resolve.h):
    // resolves displayed_open_blueprint() while a staged update is pending, or
    // open_blueprint() when not staged; blueprint.no_open_blueprint when none
    // is displayed.
    PanelData resolve_displayed(std::string_view panel_id) const;

    // A preview's blueprint, for the app to draw; reading it counts as using it.
    PreviewState preview(std::string_view id) const;

    // The data sources of the kinds the app serves (live, feed and metric),
    // which resolve() and panel.render read; the app registers one per kind
    // with data_sources().set() (resolve.h).
    DataSources& data_sources();

    // Releases the session: the state writer writes its last snapshot, and
    // the event stream and the journal close. A host closes the queue first
    // with session.close. For a queue that is still open, this call closes it
    // with the reason shutdown and waits for the open jobs. The call does
    // file access, thus the frame thread calls it only for a queue that is
    // already shut down. The destructor does it too.
    void close();

    struct Impl;

private:
    explicit Session(LuauChecks checks);
    std::unique_ptr<Impl> impl_;
};

// Replays the journal of a workspace onto an empty open blueprint: the blueprint,
// source, panel and layout edits and blueprint.new, blueprint.open and instrument.open that
// are in effect after every undo and redo, in order (dry runs and the
// commands that do not touch the open blueprint are passed by). blueprint.open and
// instrument.open read the files as they are now. The result is the open blueprint the
// session would have, or nothing when no blueprint was opened.
struct BlueprintReplay {
    Error error;
    std::optional<blueprint::Blueprint> blueprint;
    std::vector<std::uint64_t> applied;  // the journal seqs applied
    std::vector<std::string> problems;   // lines the reader skipped
};
BlueprintReplay replay_blueprint_journal(LuauChecks checks, const std::string& workspace);

}  // namespace caliper_builder
