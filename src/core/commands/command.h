#pragma once
// The command model (design/command-layer.md, The command model): a
// CommandDescriptor describes one command, a CommandInvocation asks for one to
// run, and a CommandResult answers it. Each has its JSON form.
//
// A command name is `group.verb`: the group matches [a-z][a-z0-9]* and has no
// underscore, the verb matches [a-z][a-z0-9_]*, and the whole name has at most
// 64 characters, so the tool name `group_verb` maps back to it. An invocation
// id is up to 128 characters of A-Z a-z 0-9 . _ : - (empty means "assign one");
// a group, a merge key or a preview is 1 to 128 characters of
// A-Z a-z 0-9 . _ : / -.
// command_invocation_from_json() is strict: an unknown field, a missing name or
// origin, or a malformed field is "command.invalid_invocation"; arguments
// nested too deeply or too large are "command.invalid_args", found before they
// are copied, because copying, comparing and dumping a JSON value recurse.
//
// A result is {"id", "ok": true, "result"} or {"id", "ok": false, "error":
// {"code", "message", "where"}}, and a "command.needs_approval" error also
// carries "approval". The writers repair invalid UTF-8 in the envelope's own
// strings; `args` and `result` pass through as they are, so a caller dumps
// with nlohmann::json::error_handler_t::replace. No function here throws.
#include <core/error.h>

#include <nlohmann/json.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_net { class ControlGate; }   // protocol/net/control_gate.h

namespace caliper_builder {

// Who sent an invocation: the app's UI, the WYSIWYG builder, the agent pane,
// an outside agent through caliper-mcp, a program through Caliper API, or the
// browser's blueprint page, which the registry lets run reads only.
enum class CommandOrigin { ui, builder, agent, mcp, api, viewer };

const char* command_origin_name(CommandOrigin origin);
std::optional<CommandOrigin> command_origin_from_name(std::string_view name);
// The names of all origins as a refusal lists them: "ui, builder, agent, mcp, api or viewer".
std::string command_origin_names();

// What a command does, by which an agent's mode decides it (permissions.h):
// `read` reads, or proposes without changing the workspace (a stacked
// preview's begin, diff and discard); `edit` edits the open blueprint in memory,
// which undo reverses exactly; `change` does anything else that changes
// something: it writes or deletes saved data, runs a loader, replaces the open
// blueprint or the page the app shows, or moves the history; `run` acts on the
// running script that the app is attached to (a parameter, an action, a
// pause), which changes no workspace state and has no undo
// (design/instruments.md, Run Effect Class). Accept edits applies only `edit`
// without a card. Every command of the table states one (a test checks it);
// `unset`, which a descriptor made elsewhere may leave, counts as `change`, so
// a command nobody classified asks.
enum class CommandEffect { unset, read, edit, change, run };

// "read", "edit", "change" or "run" ("change" for unset).
const char* command_effect_name(CommandEffect effect);
std::optional<CommandEffect> command_effect_from_name(std::string_view name);

inline constexpr std::size_t kMaxCommandBriefChars = 90;

// A resource is a thing that two pieces of work cannot use together. The
// store writer is the one write connection of the loader store. The workspace
// files are the saved instruments and pieces under the workspace file lock.
// The history is the undo and redo stacks of the session.
enum class Resource : std::uint8_t { store_writer, workspace_files, history };
inline constexpr std::size_t kResourceCount = 3;
const char* resource_name(Resource resource);

// Two shared claims on one resource can exist together. An exclusive claim
// excludes each other claim on its resource.
enum class ClaimMode : std::uint8_t { none, shared, exclusive };

// The resources that a command row needs, with the mode of each. The claim
// table of the session (core/session/claims.h) decides each conflict on the
// drain at admission, with no wait.
struct ResourceClaims {
    std::array<ClaimMode, kResourceCount> modes{};

    constexpr ClaimMode mode(Resource r) const { return modes[static_cast<std::size_t>(r)]; }
    constexpr ResourceClaims with(Resource r, ClaimMode m) const {
        ResourceClaims out = *this;
        if (m > out.modes[static_cast<std::size_t>(r)]) out.modes[static_cast<std::size_t>(r)] = m;
        return out;
    }
    // The stronger mode of both for each resource.
    constexpr ResourceClaims merged(const ResourceClaims& other) const {
        ResourceClaims out = *this;
        for (std::size_t i = 0; i < kResourceCount; ++i)
            if (other.modes[i] > out.modes[i]) out.modes[i] = other.modes[i];
        return out;
    }
    constexpr bool conflicts(const ResourceClaims& other) const {
        for (std::size_t i = 0; i < kResourceCount; ++i)
            if (modes[i] != ClaimMode::none && other.modes[i] != ClaimMode::none &&
                (modes[i] == ClaimMode::exclusive || other.modes[i] == ClaimMode::exclusive))
                return true;
        return false;
    }
};

// The open job that holds a resource, as a busy refusal names it.
struct ClaimHolder {
    std::uint64_t job = 0;
    Resource resource = Resource::history;
};

// When a command answers with a job receipt. A job returns its ID at once,
// and its end event carries the result. `by_step` is for history.undo and
// history.redo: they are jobs only when a step holds a record whose replay
// needs file access or SQL, because the session sequence does neither.
enum class JobUse : std::uint8_t { never, always, by_step };

struct CommandDescriptor {
    std::string name;     // group.verb
    std::string brief;    // one sentence of at most kMaxCommandBriefChars characters, for tool selection
    std::string summary;  // what the command does, for an agent that has never seen Caliper
    nlohmann::json args = nlohmann::json::object();    // JSON Schema of the arguments (an object schema)
    nlohmann::json result = nlohmann::json::object();  // JSON Schema of the result
    std::vector<nlohmann::json> examples;              // argument objects that pass `args`
    bool mutates = false;       // changes workspace state; journaled and undoable
    bool destructive = false;   // deletes or overwrites saved data, or runs a Python loader
    bool frame_thread = false;  // must run on the app's frame thread
    // Whether an agent may run it: the origins agent and mcp. history.undo
    // and history.redo are the person's tools and say false; the registry
    // refuses them to agents with command.not_allowed, and the clients that
    // build an agent's tools from the table leave them out.
    bool agents = true;
    // Only table entries with an approval path advertise it to tools.
    bool needs_approval = false;
    CommandEffect effect = CommandEffect::unset;  // what it does (above)
    nlohmann::json job_result;  // The end event carries this value. Null for an immediate result.
    JobUse job = JobUse::never;  // Immediate commands return their result on the drain.
    // An immediate command holds its claims for its own drain turn. A job
    // holds them from admission to its reply. Not in the JSON form, because
    // a client needs only the outcome: a receipt or the busy refusal.
    ResourceClaims claims;
    bool barrier = false;  // Only a command that needs a rendered frame suspends the drain.
};

Error check_command_name(std::string_view name);

// Checks the name, the brief, the summary, both schemas (within the subset;
// `args` an object schema) and that every example passes `args`
// ("command.bad_descriptor").
Error check_command_descriptor(const CommandDescriptor& descriptor);

// {"name", "brief", "summary", "args", "result", "examples", "mutates",
// "destructive", "frame_thread", "agents", "effect"}.
nlohmann::json command_descriptor_to_json(const CommandDescriptor& descriptor);

// "panel_create" for "panel.create", and back; an empty string when the input
// is not a well-formed name.
std::string command_tool_name(std::string_view command_name);
std::string command_name_from_tool(std::string_view tool_name);

inline bool is_run_control(std::string_view name) {
    return name == "run.pause" || name == "run.action" || name == "run.set_param";
}

// The default journal records these commands by sender.
inline bool journals_by_sender(std::string_view name) {
    return name == "state.set" || name == "control.set" || name == "selection.set" ||
           name == "cursor.set" || name == "cursor.step" || name == "run.eval";
}

// These entries affect the session, app or producer without a document edit.
inline bool journals_outside_history(std::string_view name) {
    return is_run_control(name) || name == "app.launch" || name == "app.detach" || journals_by_sender(name);
}

// Whether the command takes the argument `instrument`, and without it acts on the open blueprint of the app window. The
// browser page names the instrument of each control, because the app window can open another one before the command
// arrives. The page has no command table to read this from.
inline bool takes_instrument(std::string_view name) {
    for (const std::string_view command :
         {"annotation.pick", "blueprint.get", "control.set", "cursor.get", "cursor.set", "cursor.step", "page.snapshot",
          "panel.data", "run.eval", "selection.get", "selection.input", "selection.set", "state.get", "state.set",
          "stroke.input"})
        if (name == command) return true;
    return false;
}

// The client of the inline chat agent (CommandInvocation::client).
inline constexpr const char* kInlineChatClient = "widget";

struct CommandInvocation {
    std::string id;  // empty: the registry assigns "c-<n>"
    std::string name;
    nlohmann::json args = nlohmann::json::object();
    CommandOrigin origin = CommandOrigin::ui;
    std::string group;      // empty: none
    std::string merge_key;  // empty: none
    // The id of a stacked preview of the open blueprint (Session, preview.begin):
    // an edit of the open blueprint applies to the preview instead, and blueprint.get,
    // blueprint.validate and panel.render read it. Commands that do not read or
    // edit the open blueprint ignore it. Over Caliper API it is the header
    // X-Caliper-Preview. Empty: none.
    std::string preview;
    // Which agent the app started sent it, from the token of the request,
    // never from the request itself: "chat" for the side chat's agent,
    // "widget" for the widget agent's sidecar; empty for every other caller.
    // An agent's mode and rules (permissions.h) govern the origin agent with
    // the client "chat", and the origin mcp. 0 to 32 characters of a-z.
    std::string client;
    // The UI panel that issued cmd.run. Internal context, never a JSON argument.
    std::string source_panel;
    // Native instrument context for a run.eval submitted by a UI piece.
    std::string evaluation_owner;
    std::string evaluation_id;
    std::string parent_evaluation;
    std::string evaluation_run;
    std::string evaluation_attachment;
    // Out-of-band binary payloads (for example, a Luau buffer passed via cmd.run)
    // keyed by argument field name so JSON schema checks and CommandJournal stay tiny.
    std::map<std::string, std::shared_ptr<const std::vector<std::uint8_t>>> buffers;
    // Opaque turn identity from the authenticated transport. Never serialized.
    std::string agent_turn;
    // The identity that the server gave to the connection of this command. The
    // server makes a random one with each token that it issues, and the token
    // of the request selects it, never a field of the request. Two
    // connections never share one, also after a restart of the server. It is
    // empty for a call in the process of the app, and for the shared token of
    // the API file, which each outside client can read. approval.decide from
    // a browser page decides only the cards of its own connection. Never
    // serialized.
    std::string connection;
    std::shared_ptr<const std::atomic<bool>> turn_open;  // shared with the authenticated connection or prompt
    // The app's Save Instrument dialog names the draft in the same write.
    // This context comes from the local dialog and is never serialized.
    std::string instrument_save_title;
    // Only Save as Copy asks for the open instrument's guide with the edited blueprint.
    bool instrument_save_copy = false;
    // A local file action can open its copy only while the original document
    // is still open. Zero expects an empty workspace. Never serialized.
    std::optional<std::uint64_t> expected_document;
    // An Undo button for a specific change names the step it showed.
    std::optional<std::uint64_t> expected_history_step;
    // A local caller can cancel a queued edit before it knows the step number.
    std::string expected_history_group;
    // Local request from the inline widget. Never read from the wire.
    bool preview_in_window = false;
    // A desktop tab switch belongs to the page that asked for it. Home
    // releases the choice before a queued open can replace the document.
    // Never serialized.
    std::optional<std::weak_ptr<const std::string>> instrument_open_choice;
    // Only the hub sets this after it checks the viewer and the selected producer.
    // No JSON field or HTTP header can grant a caller that route.
    std::shared_ptr<caliper_net::ControlGate> stream_control;
    // A queued click belongs to the attachment that drew it, even across a reconnect.
    std::optional<std::string> control_attachment;

    // A local slider streams intermediate values. Release commits the edit once.
    bool parameter_drag = false;
    // The number that a window gave its own command, for BlueprintRuntime::note_command_answer(). Zero for
    // none. Never serialized.
    std::uint64_t window_command = 0;

    // A browser also uses the UI origin, but its connection has an identity.
    bool local_window() const {
        return origin == CommandOrigin::ui && client.empty() && connection.empty();
    }
};

// The party that submitted a command: the connection that it came in.
// The answer of the command belongs to this party. That answer is the
// response that approval.result reads and the result or error at the end of
// a command job. A caller that is not the owner sees that the command ended,
// but not its answer, because IDs are sequential and an answer can hold the
// data of the person. The owner holds no origin and no client name, because
// two connections can have the same names. A command with no connection
// belongs to the person alone, because nothing identifies its sender.
// Only the identity stays, because the command can carry large buffers.
struct CommandOwner {
    std::string connection;

    explicit CommandOwner(const CommandInvocation& request) : connection(request.connection) {}

    // Whether `caller` reads the answer, withdraws a request that waits, or
    // cancels the job.
    bool allows(const CommandInvocation& caller) const {
        return caller.local_window() || (!connection.empty() && connection == caller.connection);
    }
};

// Checks the id, the name, the group and the merge key, and that `args` is an
// object ("command.invalid_invocation").
Error check_command_invocation(const CommandInvocation& invocation);

nlohmann::json command_invocation_to_json(const CommandInvocation& invocation);

struct CommandInvocationParse {
    CommandInvocation invocation;
    Error error;
};
CommandInvocationParse command_invocation_from_json(const nlohmann::json& value);

// A result that its handler hands over as an immutable object, to be written as JSON later and off
// the frame thread. The writer owns the page data or the captured pixels. It can run more than
// once, on any thread, and never touches the session. An encode error belongs to this request.
class DeferredResult {
public:
    virtual ~DeferredResult() = default;
    virtual nlohmann::json write(Error& error) const = 0;
    // An event page can append the shared text of each completed job.
    virtual std::string write_text(Error& error) const;
    // A follow can wait for another publication. A shared encoder tests readiness before it
    // takes a slot. If the visible version did not change, try_write releases that slot again.
    virtual bool ready() const { return true; }
    virtual std::optional<nlohmann::json> try_write(Error& error) const { return write(error); }
    virtual void cancel() const {}   // Interrupt a blocking write on a disconnected socket.
};

struct CommandResult {
    std::string id;
    bool ok = false;
    // The job record and each follower hold the same immutable value.
    const nlohmann::json& result() const;
    const std::string& result_text() const;   // The transport encodes a job result once.
    Error error;                                       // when not ok
    std::string approval;                              // with command.needs_approval
    // When ok: the result to write in place of `result` (command_result_to_json()), or null.
    std::shared_ptr<const DeferredResult> deferred;
    // The queue counts each command that it completes, but not a read. A frame includes this command when
    // FrameSnapshot::completed is not smaller. Zero for a read and for a command that did not reach the queue.
    // Caliper API gives it in the response header X-Caliper-Completed, never in the envelope.
    std::uint64_t completed = 0;

    static CommandResult success(std::string id, nlohmann::json result);
    static CommandResult failure(std::string id, Error error);
    // The refusal of an immediate command that needs a resource of an open
    // job. `error.job` is that job: the caller follows its end event and
    // submits the command again.
    static CommandResult busy(std::string id, std::uint64_t holder, Resource resource);

private:
    struct Payload;
    std::shared_ptr<const Payload> payload_;
};

// {"id", "ok", "result"} or {"id", "ok", "error"}; a deferred result is written here.
nlohmann::json command_result_to_json(const CommandResult& result);
std::string command_result_text(const CommandResult& result);
// The result's value: its deferred result written, else `result`.
nlohmann::json command_result_value(const CommandResult& result, Error* error = nullptr);

struct CommandResultParse {
    CommandResult result;
    Error error;
};
CommandResultParse command_result_from_json(const nlohmann::json& value);

}  // namespace caliper_builder
