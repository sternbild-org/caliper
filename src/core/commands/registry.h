#pragma once
// CommandRegistry: the command layer's core (design/command-layer.md). It
// maps command names to descriptors and handlers, and runs an invocation:
//   1. checks the invocation, finds the command, validates the arguments
//      against its schema, then checks that a handler is bound and, for a
//      frame_thread command, the thread (command.invalid_invocation,
//      command.unknown, command.invalid_args, command.not_bound,
//      command.wrong_thread);
//   2. asks the approval policy, and on ask parks the invocation with what
//      the approval review gives (a blueprint edit's diff) and answers
//      command.needs_approval with an approval id;
//   3. runs the handler; an exception that escapes it becomes
//      command.handler_failed, and a handler that invokes a command gets
//      command.reentrant;
//   4. for a mutating command, writes the journal's do event (also for a
//      failure or a denial) and files the undo record in the history, then
//      runs the handler's follow-ups, if any, as one step of their own. A
//      handler that reports `no_effect` (a dry run, or an edit that changed
//      nothing) is treated as a read: no undo step is filed, the redo stack
//      and merging are kept, and no journal line is written unless the
//      journal also records read-only commands.
// history.undo, history.redo and history.list are built in: every registry
// has them, bound to the history it owns. Undo and redo are the person's
// tools (their descriptors say agents = false), so the origins agent and mcp
// get command.not_allowed for them; an agent reverts a change with an edit. Undoing or redoing a step asks the
// approval policy about each destructive command in it, with the history
// command's origin; a failed undo or redo rolls the step back, drops the
// steps that depend on it and answers history.undo_failed or
// history.redo_failed (history.inconsistent if the rollback fails too).
// If a loader run fails during redo, a successful rollback keeps the
// step and returns the loader error. A file error after the store commits
// leaves the new catalog in place and clears the inconsistent history.
//
// Resources. Each command row declares the resources that it needs
// (command.h, ResourceClaims), and the claim gate of the session decides each
// conflict at admission with no wait. An immediate command that needs a
// resource of an open job ends with command.busy and the ID of that job. A
// job waits as a job behind the holder. A history move takes the history in
// shared mode for its own drain turn. When a step holds a record whose replay
// needs file access or SQL, the move is a job: it takes the history in
// exclusive mode and the resources of its records, each such record runs on a
// worker, and the history moves only in the reply turns on the drain.
//
// Nothing waits for the history. A history move that conflicts with an open
// job ends with command.busy, and so does each command, job or immediate,
// that changes the workspace while a history job is open. The reason is that
// a move changes the meaning of every later workspace edit.
//
// The registry lock protects history, journal and approval reads. A session
// routes invocations and decisions through its queue, including local calls.
#include <core/commands/approval.h>
#include <core/commands/command.h>
#include <core/commands/history.h>
#include <core/commands/journal.h>
#include <core/error.h>
#include "core/events_gen.h"
#include "core/jobs/job_control.h"
#include <deque>
#include <memory>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <any>
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace caliper_builder {

class DrainToken;
struct CommandContext {
    const CommandInvocation& invocation;
    const CommandDescriptor& descriptor;
    bool redo = false;  // the handler runs again to redo its command
    const std::string* approved_digest = nullptr;  // identity of reviewed content, when the card binds it
    const nlohmann::json* approved_review = nullptr;  // the review from the card that was approved
    std::string_view allowed_by = {};  // the mode or rule that allowed the command without a card
    const DrainToken* drain = nullptr;  // Standalone registries own no session.
    const EditComparison* approved_edit = nullptr;
};

// What a handler returns: a result object or an error, and for a mutating
// command that succeeded, its undo record (empty when it cannot
// be undone). `no_effect` says that the command changed nothing, as a dry run
// does whether it succeeds or fails, so the registry treats it as a read and
// ignores any undo record.
//
// `follow_ups` are invocations that the registry runs after the handler
// succeeds, in order, as one new undo step (preview.commit returns the edits
// of the preview it commits). They share one non-empty group, and each names a
// bound command that mutates, is not destructive and is not a history
// command, with arguments that pass its schema; all are checked before any
// runs. They are not sent to the approval policy, because the handler's own
// invocation was the approval, and they take the ids <id>.1, <id>.2, ...
// The handler's own invocation is journaled first, then each follow-up that
// changed something. When one fails, the ones that ran are undone, newest
// first, none of them is journaled, and the invocation fails with that error.
// The handler's own undo record and `no_effect` are ignored when it returns
// follow-ups.
struct CommandOutput {
    nlohmann::json result = nlohmann::json::object();
    Error error;
    std::string approval;  // with command.needs_approval: the ID of the card that waits
    UndoRecord undo;
    bool no_effect = false;
    std::vector<CommandInvocation> follow_ups;
    // The arguments that the journal and the redo record keep in place of the
    // invocation's, when the handler completed them (camera.save adds the
    // app's orbit, so that a replay needs no app); null keeps the invocation's.
    nlohmann::json recorded_args;
    // A success whose result is written later, off the frame thread (command.h, DeferredResult).
    std::shared_ptr<const DeferredResult> deferred;

    // A queued frame read keeps its original promise until the display can finish the read.
    struct Read;
    std::shared_ptr<Read> read;

    // A job owns its work until the drain calls finish with the output.
    // Only the drain may apply changes to session state and record undo.
    using Finish = std::function<CommandResult(CommandOutput)>;
    std::function<CommandResult(Finish)> start;

    static CommandOutput ok(nlohmann::json result, UndoRecord undo = {});
    static CommandOutput fail(Error error);
    // A success that changed nothing.
    static CommandOutput unchanged(nlohmann::json result);
};

struct CommandOutput::Read {
    // Workers signal the event only. The owner resumes on its next drain.
    std::shared_ptr<std::atomic_bool> ready = std::make_shared<std::atomic_bool>(false);
    std::function<std::optional<CommandOutput>()> resume;
};

using CommandHandler = std::function<CommandOutput(const CommandContext&)>;

// A job runs as a plan. The drain calls the plan when the claims of the job
// are granted, and again after each worker leg with the fault of that leg, if
// it had one. The plan gives the next leg, or no leg and the end of the job.
// Only the plan touches session state. A history leg borrows the writer
// only while the job holds its exclusive claim.
class StoreWriter;
using JobLeg = std::function<void(JobControl&, StoreWriter*)>;
struct JobStep {
    JobLeg leg;
    CommandOutput end;
};
using JobPlan = std::function<JobStep(JobControl& control, const Error& fault)>;

// The claim table and the job start of the session, as the registry uses
// them. A registry with no gate grants each claim and has no jobs.
struct ClaimGate {
    std::function<std::optional<ClaimHolder>(const ResourceClaims&)> holder;
    std::function<CommandOutput(const CommandContext&, const ResourceClaims&, JobPlan)> job;
};

// A history record whose replay needs file access or SQL has two parts.
//
// The worker part runs on a worker with the granted claims of its kind. It
// gets the record by value. Only a granted store job has a writer.
// It first checks the record against the present state, and it calls commit() on
// the job control before its first write. When the commit fails, it returns
// command.cancelled and changes nothing. It returns its fault and the data
// that the drain part needs. Empty data means that nothing changed.
//
// The drain part runs on the drain when the worker part returned data, also
// beside a fault, because a change that is half made still needs its state
// change. It makes the small state change of the record, with no file access
// and no SQL. It can update the fields that the opposite move reads.
struct UndoWorked {
    Error error;
    std::any data;
    bool keep_redo = false;  // Return this fault after rollback and leave the redo stack intact.
};
using UndoWork = std::function<UndoWorked(const nlohmann::json& fields, bool undo, JobControl&, StoreWriter*)>;
// While loader outputs are private, the session can keep the document that
// uses them private too. Only the drain sees this document.
struct Document;
using UndoEdit = std::function<Error(nlohmann::json& fields, bool undo, std::shared_ptr<Document>* pending)>;
using UndoApply = std::function<Error(nlohmann::json& fields, bool undo, std::any& data,
                                      std::shared_ptr<Document>& pending)>;
// Store records stage their redo in order on the same writer. The worker
// that completes the step commits or discards the batch before it replies.
using FinishRedo = std::function<UndoWorked(StoreWriter*, bool publish, const std::vector<std::any>&)>;

struct RegistryOptions {
    bool check_results = false;  // validate every result against its schema (the tests do)
    HistoryLimits history;
    std::size_t max_pending = 64;
    std::function<std::chrono::steady_clock::time_point()> steady_now;  // for the merge window; tests set it
    std::function<std::chrono::system_clock::time_point()> wall_now;    // for timestamps; tests set it
};

// The descriptors of history.undo, history.redo and history.list.
std::vector<CommandDescriptor> history_command_descriptors();

// A card owns the publication until its decision. Consent precedes execution,
// thus the answer does not depend on the command's eventual success.
class ApprovalPublication {
public:
    virtual ~ApprovalPublication() = default;
    virtual void finish(ApprovalState state, const CommandResult& result) = 0;
};
using ApprovalRecord = std::unique_ptr<ApprovalPublication>;
using ApprovalObserver = std::function<ApprovalRecord(const std::string&, const CommandInvocation&)>;

// A local window can see every pending review. It needs the disposition
// of a closed review, but the caller keeps the command output.
struct ApprovalList {
    struct Decision {
        CommandResult result;     // without the output of the command
        std::string connection;   // that asked for the command (CommandOwner)
    };
    std::vector<PendingApproval> pending;
    std::map<std::string, Decision> decisions;
    std::optional<CommandResult> outcome(const std::string& id) const {
        const auto it = decisions.find(id);
        if (it == decisions.end()) return std::nullopt;
        return it->second.result;
    }
};

class CommandRegistry {
public:
    explicit CommandRegistry(RegistryOptions options = {});
    CommandRegistry(const CommandRegistry&) = delete;
    CommandRegistry& operator=(const CommandRegistry&) = delete;

    // Adds a command, with or without its handler (command.bad_descriptor
    // for a descriptor that fails check_command_descriptor() or a name taken).
    Error add(CommandDescriptor descriptor, CommandHandler handler = {});
    // Adds every descriptor that is not there yet, such as the descriptor
    // table; the history commands keep their built-in handlers.
    Error add_all(const std::vector<CommandDescriptor>& descriptors);
    Error bind(std::string_view name, CommandHandler handler);

    // The owner binds one handler per kind. A document undo can update its redo snapshot.
    using UndoHandler = std::function<Error(nlohmann::json& fields, bool undo)>;
    using UndoValidator = std::function<bool(const nlohmann::json& fields)>;
    void bind_undo(std::string kind, UndoValidator validate, UndoHandler apply);
    void bind_undo(std::string kind, UndoValidator validate, UndoEdit edit);
    // A kind whose replay needs file access or SQL. A move over such a
    // record is a job with these claims.
    void bind_undo(std::string kind, UndoValidator validate, const ResourceClaims& claims, UndoWork work,
                   UndoApply apply, FinishRedo finish = {});
    // Refuse an unknown kind, version or invalid payload before a record enters history.
    // Return nullopt on refusal. When requested, report the reason to the caller.
    std::optional<UndoRecord> decode_undo_record(const nlohmann::json& value, std::string* refusal = nullptr) const;
    std::vector<std::string> undo_kinds() const;

    std::optional<CommandDescriptor> descriptor(std::string_view name) const;
    std::vector<CommandDescriptor> descriptors() const;  // in the order added
    bool is_bound(std::string_view name) const;

    void set_approval_policy(ApprovalPolicy policy);  // empty: the default policy
    void set_approval_review(ApprovalReview review);  // empty: no review is kept
    void set_approval_check(ApprovalCheck check);     // empty: an approval always holds
    void set_approval_notes(ApprovalNotes notes);     // empty: no notes
    void set_approval_observer(ApprovalObserver observer);   // empty: nobody hears
    void set_journal(CommandJournal* journal);        // not owned; may be null
    void set_frame_thread(std::optional<std::thread::id> id);

    CommandResult invoke(CommandInvocation invocation);
    // Runs a parked invocation the person approved. When the approval check
    // says that the content it was approved for changed, the approval is
    // void. The queue requests a fresh review with `reissue`. The policy
    // is asked again and, if it asks, the invocation is parked anew with the
    // review of the new content and the call answers command.needs_approval
    // with the new approval id; without, it answers history.conflict, which
    // is journaled like a denial. A stale run.start also answers
    // history.conflict if the policy now allows it without a card.
    CommandResult approve(const std::string& approval_id, bool reissue = false);
    CommandResult deny(const std::string& approval_id);
    CommandResult cancel_approval(const std::string& approval_id, Error error = {});
    std::size_t cancel_pending();
    bool approval_decided(const std::string& id) const;
    std::optional<CommandResult> approval_outcome(const std::string& approval_id) const;
    CommandOutput approval_result(const std::string& id, const CommandInvocation& caller) const;
    std::vector<PendingApproval> pending_approvals() const;
    std::shared_ptr<const ApprovalList> approval_snapshot() const;

    // The last error from writing the journal; commands do not fail for it.
    Error journal_error() const;

    struct HistoryState {
        bool can_undo = false;
        bool can_redo = false;
        std::vector<HistoryStepSummary> undo;  // newest first
        std::vector<HistoryStepSummary> redo;
        std::size_t bytes = 0;
    };
    HistoryState history_state(std::size_t limit = 50) const;
    // A consistent copy of both stacks, including the fields for each undo and redo.
    CommandHistory history_snapshot() const;
    void restore_history(std::vector<HistoryStep> undo, std::vector<HistoryStep> redo);
    // A successful mutation without a history change can retry a failed checkpoint.
    void set_history_observer(std::function<void(bool changed)> observer);
    void set_claim_gate(ClaimGate gate);
    void stop_commands();

private:
    // A session installs a queue before it publishes the registry. Only the
    // queue can dispatch. A standalone registry has no session to serialize.
    friend class CommandQueue;
    class CommandQueue* queue_ = nullptr;
    CommandResult dispatch(CommandInvocation inv);
    CommandResult dispatch_approval(const std::string& id, bool reissue);
    CommandResult dispatch_denial(const std::string& id);
    struct Entry {
        CommandDescriptor descriptor;
        CommandHandler handler;  // Empty for the history commands, which run() answers itself.
        bool bound() const;
    };
    struct Parked {
        std::string approval;
        CommandInvocation invocation;
        std::string requested_at;
        std::vector<std::uint64_t> steps;  // for history.undo and history.redo: the steps it would touch
        ApprovalContent content;
        ApprovalRecord publication;
    };

    CommandResult run(std::unique_lock<std::recursive_mutex>& lock, CommandInvocation& inv, const Entry& entry, const std::vector<std::uint64_t>& steps,
                      const std::string& allowed_by = {}, const ApprovalContent* approved = nullptr);
    ApprovalNote ask_notes(const CommandDescriptor& d, const CommandInvocation& inv);
    CommandResult complete(CommandInvocation& inv, const Entry& entry, const std::string& allowed_by,
                           CommandOutput out);
    CommandResult run_follow_ups(const CommandInvocation& inv, const Entry& entry, CommandOutput& out);
    struct Move;
    CommandResult run_history_move(const CommandInvocation& inv, const Entry& entry, bool undo,
                                   const std::vector<std::uint64_t>& steps);
    JobLeg advance_move(Move& move, JobControl* control, const Error& fault, CommandResult& result);
    CommandResult run_history_list(const CommandInvocation& inv);
    std::pair<ApprovalDecision, std::vector<std::uint64_t>> history_decision(const CommandInvocation& inv, bool undo);
    ApprovalDecision ask_policy(const CommandDescriptor& d, const CommandInvocation& inv);
    CommandOutput call(const Entry& entry, const CommandInvocation& inv, bool redo,
                       const ApprovalContent* approved = nullptr, std::string_view allowed_by = {});
    Error apply_record(HistoryRecord& record, bool undo, std::shared_ptr<Document>* pending = nullptr);
    bool record_request(const CommandInvocation& inv, bool changed) const;
    std::uint64_t journal_do(const CommandInvocation& inv, bool ok, const std::string& error,
                             const std::string& allowed_by = {});
    void journal_history(const CommandInvocation& inv, bool undo, const std::string& group,
                         std::vector<std::uint64_t> seqs, bool ok, const std::string& error);
    bool wrong_thread(const CommandDescriptor& d) const;
    std::string now_text() const;
    CommandResult finish_refused(const CommandInvocation& inv, const Entry& entry, const std::string& code,
                                 std::string message);
    CommandResult store_answer(const Parked& card, CommandResult result);
    CommandResult finish_approval(const Parked& card, ApprovalState state, CommandResult result);
    CommandResult decide(const std::string& approval_id, ApprovalState state, Error error);
    CommandResult park(const CommandInvocation& inv, const Entry& entry, std::vector<std::uint64_t> steps);

    RegistryOptions options_;
    mutable std::recursive_mutex mutex_;
    std::map<std::string, Entry, std::less<>> commands_;
    struct UndoBinding {
        UndoValidator validate;
        UndoEdit apply;
        ResourceClaims claims;
        UndoWork work;  // Set in place of `apply` for a kind that needs a worker.
        UndoApply drain;
        FinishRedo finish;
    };
    std::map<std::string, UndoBinding, std::less<>> undo_handlers_;
    std::vector<std::string> order_;
    std::vector<Parked> pending_;
    mutable std::shared_ptr<const ApprovalList> approvals_;
    struct Answer {
        std::string id;
        CommandOwner owner;
        CommandResult result;
    };
    std::deque<Answer> answers_;
    CommandHistory history_;
    std::function<void(bool)> history_observer_;
    ClaimGate gate_;
    bool stopped_ = false;
    CommandJournal* journal_ = nullptr;
    ApprovalPolicy policy_;
    ApprovalReview review_;
    ApprovalCheck check_;
    ApprovalNotes notes_;
    ApprovalObserver observer_;
    std::optional<std::thread::id> frame_thread_;
    std::uint64_t next_invocation_ = 1;
    std::uint64_t next_approval_ = 1;
    Error journal_error_;
};

}  // namespace caliper_builder
