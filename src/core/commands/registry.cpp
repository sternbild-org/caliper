#include <core/commands/registry.h>
#include <core/command_keys.gen.h>
#include <core/commands/command_table.h>
#include <core/commands/queue.h>
#include <core/commands/schema.h>

#include "protocol/caliper_codes.gen.h"
#include "protocol/caliper_versions.gen.h"

#include <algorithm>
#include <exception>
#include <tuple>
#include <utility>

namespace caliper_builder {

namespace {

using nlohmann::json;

// Set while a command or history handler runs on this thread,
// so that a handler cannot invoke a command.
thread_local bool g_in_handler = false;

struct HandlerScope {
    bool previous = g_in_handler;
    HandlerScope() { g_in_handler = true; }
    ~HandlerScope() { g_in_handler = previous; }
};

// The fault of a handler that starts a job where the caller gets its result in
// this turn: a row with an immediate result, or a follow-up of a command.
CommandOutput refused_start(const std::string& name) {
    return CommandOutput::fail(Error(caliper_codes::kCommandHandlerFailed,
                                     "The command " + name + " promises an immediate result, but its handler started a job.",
                                     name));
}

bool is_history(std::string_view name) {
    return name == "history.undo" || name == "history.redo" || name == "history.list";
}

ApprovalDecision stricter(ApprovalDecision a, ApprovalDecision b) {
    auto rank = [](ApprovalDecision d) { return d == ApprovalDecision::deny ? 2 : d == ApprovalDecision::ask ? 1 : 0; };
    return rank(a) >= rank(b) ? a : b;
}

std::size_t steps_arg(const json& args, std::size_t fallback) {
    if (args.contains("steps") && args["steps"].is_number()) {
        const double d = args["steps"].get<double>();
        if (d >= 1) return static_cast<std::size_t>(d);
    }
    return fallback;
}

}  // namespace

ApprovalDecision default_approval_policy(const CommandDescriptor& d, const CommandInvocation& inv) {
    if (inv.origin == CommandOrigin::ui || inv.origin == CommandOrigin::builder) return ApprovalDecision::allow;
    if (!d.destructive) return ApprovalDecision::allow;
    return ApprovalDecision::ask;
}

json pending_approval_to_json(const PendingApproval& p) {
    return json{{"approval", p.approval},
                {"invocation", command_invocation_to_json(p.invocation)},
                {"summary", p.summary},
                {"requested_at", p.requested_at},
                {"review", p.review}};
}

std::vector<CommandDescriptor> history_command_descriptors() {
    std::vector<CommandDescriptor> out;
    for (const char* name : {"history.undo", "history.redo", "history.list"})
        if (const CommandDescriptor* d = find_command_descriptor(name)) out.push_back(*d);
    return out;
}

bool CommandRegistry::Entry::bound() const { return handler || is_history(descriptor.name); }

CommandRegistry::CommandRegistry(RegistryOptions options) : options_(std::move(options)), history_(options_.history) {
    if (!options_.steady_now) options_.steady_now = [] { return std::chrono::steady_clock::now(); };
    if (!options_.wall_now) options_.wall_now = [] { return std::chrono::system_clock::now(); };
    if (options_.max_pending == 0) options_.max_pending = 1;
    for (auto& d : history_command_descriptors()) {
        if (d.mutates) d.claims = d.claims.with(Resource::history, ClaimMode::shared);
        const std::string name = d.name;
        commands_.emplace(name, Entry{std::move(d), {}});
        order_.push_back(name);
    }
}

Error CommandRegistry::add(CommandDescriptor d, CommandHandler handler) {
    if (Error err = check_command_descriptor(d)) return err;
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (commands_.count(d.name))
        return Error(caliper_codes::kCommandBadDescriptor, "A command of this name is already in the registry.", d.name);
    // Each command that files an undo step changes the history in its own
    // turn, thus it shares the history and waits for no one. Only a history
    // job holds the history across turns, in exclusive mode.
    if (d.mutates) d.claims = d.claims.with(Resource::history, ClaimMode::shared);
    const std::string name = d.name;
    commands_.emplace(name, Entry{std::move(d), std::move(handler)});
    order_.push_back(name);
    return {};
}

Error CommandRegistry::add_all(const std::vector<CommandDescriptor>& descriptors) {
    for (const auto& d : descriptors) {
        {
            std::lock_guard<std::recursive_mutex> lock(mutex_);
            if (commands_.count(d.name)) continue;
        }
        if (Error err = add(d)) return err;
    }
    return {};
}

void CommandRegistry::bind_undo(std::string kind, UndoValidator validate, UndoHandler apply) {
    bind_undo(std::move(kind), std::move(validate),
              [apply = std::move(apply)](json& fields, bool undo, std::shared_ptr<Document>*) {
                  return apply(fields, undo);
              });
}

void CommandRegistry::bind_undo(std::string kind, UndoValidator validate, UndoEdit edit) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    undo_handlers_.insert_or_assign(std::move(kind), UndoBinding{std::move(validate), std::move(edit), {}, {}, {}, {}});
}

void CommandRegistry::bind_undo(std::string kind, UndoValidator validate, const ResourceClaims& claims, UndoWork work,
                                UndoApply apply, FinishRedo finish) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    undo_handlers_.insert_or_assign(std::move(kind), UndoBinding{
        std::move(validate), {}, claims, std::move(work), std::move(apply), std::move(finish)});
}

std::optional<UndoRecord> CommandRegistry::decode_undo_record(const json& value, std::string* refusal) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto refuse = [&](std::string message) {
        if (refusal) *refusal = std::move(message);
        return std::nullopt;
    };
    if (!value.is_object() || !value.contains("version") || !value["version"].is_number_integer())
        return refuse("The undo record needs an integer version.");
    if (value["version"] != caliper_versions::kUndoRecord) return refuse("The undo record version is unsupported.");
    if (!value.contains("kind") || !value["kind"].is_string()) return refuse("The undo record needs a kind.");
    const auto& kind = value["kind"].get_ref<const std::string&>();
    const auto binding = undo_handlers_.find(kind);
    if (kind.empty() || binding == undo_handlers_.end() || !binding->second.validate ||
        (!binding->second.apply && !binding->second.work))
        return refuse("Unknown undo record kind: " + kind + ".");

    auto valid = [&](const json& fields) {
        try {
            return fields.is_object() && binding->second.validate(fields);
        } catch (const std::exception&) {
            return false;
        }
    };
    const auto fields = value.find("fields");
    if (fields == value.end() || !valid(*fields)) return refuse("Invalid fields for undo record " + kind + ".");
    const auto redo = value.find("merged_redo");
    if (redo != value.end() && !valid(*redo)) return refuse("Invalid merged_redo for undo record " + kind + ".");
    if (value.size() != (redo == value.end() ? 3u : 4u)) return refuse("The undo record has an unknown member.");
    if (refusal) refusal->clear();
    return UndoRecord{kind, *fields, redo == value.end() ? json(nullptr) : *redo};
}

std::vector<std::string> CommandRegistry::undo_kinds() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<std::string> kinds;
    for (const auto& entry : undo_handlers_) kinds.push_back(entry.first);
    return kinds;
}

Error CommandRegistry::bind(std::string_view name, CommandHandler handler) {
    if (queue_) queue_->check_sequence(); // A handler can run without the registry lock.
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const auto it = commands_.find(name);
    if (it == commands_.end()) return Error(caliper_codes::kCommandUnknown, "No command has this name.", std::string(name));
    if (is_history(name)) return Error(caliper_codes::kCommandBadDescriptor, "The history commands are built in.", std::string(name));
    it->second.handler = std::move(handler);
    return {};
}

std::optional<CommandDescriptor> CommandRegistry::descriptor(std::string_view name) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const auto it = commands_.find(name);
    if (it == commands_.end()) return std::nullopt;
    return it->second.descriptor;
}

std::vector<CommandDescriptor> CommandRegistry::descriptors() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<CommandDescriptor> out;
    for (const auto& name : order_) out.push_back(commands_.find(name)->second.descriptor);
    return out;
}

bool CommandRegistry::is_bound(std::string_view name) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const auto it = commands_.find(name);
    return it != commands_.end() && it->second.bound();
}

void CommandRegistry::set_approval_policy(ApprovalPolicy policy) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    policy_ = std::move(policy);
}

void CommandRegistry::set_approval_review(ApprovalReview review) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    review_ = std::move(review);
}

void CommandRegistry::set_approval_check(ApprovalCheck check) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    check_ = std::move(check);
}

void CommandRegistry::set_approval_notes(ApprovalNotes notes) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    notes_ = std::move(notes);
}

void CommandRegistry::set_approval_observer(ApprovalObserver observer) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    observer_ = std::move(observer);
}

CommandResult CommandRegistry::finish_approval(const Parked& card, ApprovalState state, CommandResult result) {
    if (card.publication) card.publication->finish(state, result);
    return store_answer(card, std::move(result));
}

CommandResult CommandRegistry::store_answer(const Parked& card, CommandResult result) {
    // Decision and publication share the registry lock. Keep the answers
    // for every card that can close in one batch.
    approvals_.reset();
    answers_.push_back({card.approval, CommandOwner(card.invocation), result});
    while (answers_.size() > options_.max_pending) answers_.pop_front();
    return result;
}

bool CommandRegistry::approval_decided(const std::string& id) const {
    // A status lookup must not copy a potentially large command response.
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return std::any_of(answers_.begin(), answers_.end(), [&](const auto& answer) { return answer.id == id; });
}

std::optional<CommandResult> CommandRegistry::approval_outcome(const std::string& id) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    for (auto it = answers_.rbegin(); it != answers_.rend(); ++it)
        if (it->id == id) return it->result;
    return std::nullopt;
}

CommandOutput CommandRegistry::approval_result(const std::string& id, const CommandInvocation& caller) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    // The public decision event identifies a card but grants no access to its output.
    const auto not_allowed = [] {
        return CommandOutput::fail(Error(caliper_codes::kCommandNotAllowed,
            "Only the caller or the person can read this response.", "args.approval"));
    };
    for (const auto& answer : answers_) {
        if (answer.id != id) continue;
        if (!answer.owner.allows(caller)) return not_allowed();
        return CommandOutput::ok({{"response", command_result_to_json(answer.result)}});
    }
    for (const auto& card : pending_) {
        if (card.approval != id) continue;
        if (!CommandOwner(card.invocation).allows(caller)) return not_allowed();
        CommandOutput waits = CommandOutput::fail(Error(caliper_codes::kCommandNeedsApproval,
            card.invocation.name + " still waits for the person's approval. Read the approval event with events.wait "
                                   "for the decision.", "args.approval"));
        waits.approval = id;
        return waits;
    }
    return CommandOutput::fail(Error(caliper_codes::kCommandUnknownApproval,
        "No result is available for this approval ID.", "args.approval"));
}

void CommandRegistry::set_journal(CommandJournal* journal) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    journal_ = journal;
}

void CommandRegistry::set_frame_thread(std::optional<std::thread::id> id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    frame_thread_ = id;
}

Error CommandRegistry::journal_error() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return journal_error_;
}

std::vector<PendingApproval> CommandRegistry::pending_approvals() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<PendingApproval> out;
    for (const auto& p : pending_) {
        const auto it = commands_.find(p.invocation.name);
        out.push_back(PendingApproval{p.approval, p.invocation,
                                      it != commands_.end() ? it->second.descriptor.summary : std::string(),
                                      p.requested_at, p.content.review});
    }
    return out;
}

std::shared_ptr<const ApprovalList> CommandRegistry::approval_snapshot() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (approvals_) return approvals_;
    auto list = std::make_shared<ApprovalList>();
    list->pending = pending_approvals();
    for (const auto& answer : answers_) {
        auto& [status, connection] = list->decisions[answer.id];
        connection = answer.owner.connection;
        status.ok = answer.result.ok;
        status.error = answer.result.error;
        status.approval = answer.result.approval;
    }
    approvals_ = std::move(list);
    return approvals_;
}

void CommandRegistry::restore_history(std::vector<HistoryStep> undo, std::vector<HistoryStep> redo) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    history_.restore(std::move(undo), std::move(redo));
}

void CommandRegistry::set_claim_gate(ClaimGate gate) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    gate_ = std::move(gate);
}

void CommandRegistry::set_history_observer(std::function<void(bool)> observer) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    history_observer_ = std::move(observer);
}

void CommandRegistry::stop_commands() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    stopped_ = true;
    cancel_pending();
    history_observer_ = {};
}

CommandHistory CommandRegistry::history_snapshot() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return history_;
}

CommandRegistry::HistoryState CommandRegistry::history_state(std::size_t limit) const {
    const auto history = history_snapshot();
    HistoryState s;
    s.can_undo = history.can_undo();
    s.can_redo = history.can_redo();
    s.undo = history.undo_summaries(limit);
    s.redo = history.redo_summaries(limit);
    s.bytes = history.bytes();
    return s;
}

std::string CommandRegistry::now_text() const { return command_utc_timestamp(options_.wall_now()); }

bool CommandRegistry::wrong_thread(const CommandDescriptor& d) const {
    return d.frame_thread && frame_thread_ && *frame_thread_ != std::this_thread::get_id();
}

ApprovalDecision CommandRegistry::ask_policy(const CommandDescriptor& d, const CommandInvocation& inv) {
    try {
        return policy_ ? policy_(d, inv) : default_approval_policy(d, inv);
    } catch (...) {
        return ApprovalDecision::deny;  // fail closed
    }
}

ApprovalNote CommandRegistry::ask_notes(const CommandDescriptor& d, const CommandInvocation& inv) {
    if (!notes_) return {};
    try {
        return notes_(d, inv);
    } catch (...) {
        return {};
    }
}

bool CommandRegistry::record_request(const CommandInvocation& inv, bool changed) const {
    // Slider motion previews the edit. Only the final value is a completed request.
    if (inv.parameter_drag) return false;
    if (changed || (journal_ && journal_->options().include_read_only)) return true;
    if (!journals_by_sender(inv.name)) return journals_outside_history(inv.name);
    // A piece and the chat agents share an origin. The client identifies a piece.
    return inv.origin == CommandOrigin::mcp || inv.origin == CommandOrigin::api ||
           (inv.origin == CommandOrigin::agent && inv.client != "piece");
}

std::uint64_t CommandRegistry::journal_do(const CommandInvocation& inv, bool ok, const std::string& error,
                                          const std::string& allowed_by) {
    if (!journal_) return 0;
    JournalEvent e;
    e.allowed_by = allowed_by;
    e.ts = now_text();
    e.origin = inv.origin;
    e.name = inv.name;
    // Every journal path, including policy refusals, omits tensor payloads.
    if (inv.name == "run.eval" && inv.args.is_object()) {
        e.args = json::object();
        for (const char* key : {"request_id", "shape_count", "values_count", "buffer_bytes"}) {
            const auto it = inv.args.find(key);
            if (it != inv.args.end() && it->is_number_integer()) e.args[key] = *it;
        }
        auto record_source = [&](const json& args) {
            const auto it = args.find("source");
            if (it != args.end() && it->is_string() && it->get_ref<const std::string&>().size() <= 256)
                e.args["source"] = *it;
        };
        record_source(inv.args);
        if (const auto it = inv.args.find("shape"); it != inv.args.end() && it->is_array()) {
            // Match the eight-dimension eval input contract before handler validation.
            if (it->size() <= 8 && std::all_of(it->begin(), it->end(), [](const json& dim) {
                    return dim.is_number_integer();
                })) e.args["shape"] = *it;
            else e.args["shape_count"] = it->size();
        }
        if (const auto it = inv.args.find("values"); it != inv.args.end()) {
            if (it->is_array()) e.args["values_count"] = it->size();
            else if (it->is_object()) record_source(*it);
        }
    } else {
        e.args = inv.args;
    }
    if (!inv.buffers.empty()) {
        json sizes = json::object();
        for (const auto& [key, bytes] : inv.buffers) sizes[key] = bytes ? bytes->size() : 0;
        e.args["_buffer_bytes"] = std::move(sizes);
    }
    e.ok = ok;
    e.group = inv.group;
    e.event = "do";
    e.error = error;
    // The browser session's commands (origin ui, client browser) say so; an
    // agent's client stays out of the journal, as before.
    if (inv.origin == CommandOrigin::ui) e.client = inv.client;
    const auto appended = journal_->append(std::move(e));
    if (appended.error) journal_error_ = appended.error;
    return appended.seq;
}

void CommandRegistry::journal_history(const CommandInvocation& inv, bool undo, const std::string& group,
                                      std::vector<std::uint64_t> seqs, bool ok, const std::string& error) {
    if (!journal_) return;
    JournalEvent e;
    e.ts = now_text();
    e.origin = inv.origin;
    e.name = inv.name;
    e.args = json::object();
    e.ok = ok;
    e.group = group;
    e.event = undo ? "undo" : "redo";
    e.error = error;
    e.seqs = std::move(seqs);
    const auto appended = journal_->append(std::move(e));
    if (appended.error) journal_error_ = appended.error;
}

CommandOutput CommandRegistry::call(const Entry& entry, const CommandInvocation& inv, bool redo,
                                    const ApprovalContent* approved, std::string_view allowed_by) {
    CommandContext ctx{inv, entry.descriptor, redo,
                       approved && approved->digest ? &*approved->digest : nullptr,
                       approved ? &approved->review : nullptr, allowed_by, queue_ ? &queue_->token() : nullptr,
                       approved && approved->edit ? &*approved->edit : nullptr};
    HandlerScope scope;
    try {
        CommandOutput out = entry.handler(ctx);
        if (out.error && out.error.code.empty()) out.error.code = caliper_codes::kCommandFailed;
        if (out.result.is_null()) out.result = json::object();
        return out;
    } catch (const std::exception& e) {
        return CommandOutput::fail(
            Error(caliper_codes::kCommandHandlerFailed, std::string("The handler of ") + inv.name + " failed: " + e.what(), inv.name));
    } catch (...) {
        return CommandOutput::fail(Error(caliper_codes::kCommandHandlerFailed,
                                         std::string("The handler of ") + inv.name + " threw a non-standard exception.",
                                         inv.name));
    }
}

CommandResult CommandRegistry::invoke(CommandInvocation inv) {
    if (queue_) return queue_->invoke(std::move(inv));
    // Without a queue, nothing has read a former name yet.
    inv.name = std::string(current_command_name(inv.name));
    return dispatch(std::move(inv));
}

CommandResult CommandRegistry::dispatch(CommandInvocation inv) {
    if (g_in_handler)
        return CommandResult::failure(inv.id, Error(caliper_codes::kCommandReentrant,
                                                    "A handler cannot invoke a command; it calls library functions.",
                                                    inv.name));
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    if (stopped_) return CommandResult::failure(inv.id, Error(caliper_codes::kCommandShutdown, "The session is closed."));
    if (inv.id.empty()) inv.id = "c-" + std::to_string(next_invocation_++);
    if (inv.args.is_null()) inv.args = json::object();  // no arguments, as when the field is absent
    if (Error err = check_command_invocation(inv)) return CommandResult::failure(inv.id, err);
    const auto it = commands_.find(inv.name);
    if (it == commands_.end())
        return CommandResult::failure(inv.id, Error(caliper_codes::kCommandUnknown, "No command is named " + inv.name + ".", "name"));
    const Entry& entry = it->second;
    // Each saved file operation owns its snapshot, even when a caller reuses a merge key.
    if (inv.name == "instrument.copy" || inv.name == "instrument.rename" ||
        inv.name == "instrument.remove" || inv.name == "instrument.save")
        inv.merge_key.clear();
    // A null or blank string on an optional argument whose schema excludes it
    // is the argument left out, so the policy, the review, the journal and the
    // handler see the call as it is understood.
    drop_null_optional_args(entry.descriptor.args, &inv.args);
    // The arguments first: a caller learns that its call is malformed even
    // from an app that has no handler for the command yet.
    if (Error err = validate_command_value(entry.descriptor.args, inv.args, "args")) {
        err.code = caliper_codes::kCommandInvalidArgs;
        return CommandResult::failure(inv.id, err);
    }
    // The blueprint viewer only reads. The stream hub can authorize one control
    // for its own producer. That grant never covers the app's attachment.
    if (inv.origin == CommandOrigin::viewer && !(inv.stream_control && is_run_control(inv.name)) &&
        (entry.descriptor.mutates || entry.descriptor.effect != CommandEffect::read)) {
        const char* what = entry.descriptor.mutates                        ? " changes the workspace"
                           : entry.descriptor.effect == CommandEffect::run ? " acts on the running script"
                                                                           : " changes the app's state";
        return CommandResult::failure(
            inv.id, Error(caliper_codes::kCommandNotAllowed, inv.name + what + ", and the viewer origin only reads.", "origin"));
    }
    // The person's decision on a review card comes from the person's own UI
    // only: the app's cards and its browser session, both origin ui. An
    // agent, a program with the api token and the WYSIWYG builder never decide
    // a card.
    if (inv.name == "approval.decide" && inv.origin != CommandOrigin::ui)
        return CommandResult::failure(
            inv.id, Error(caliper_codes::kCommandNotAllowed,
                          "approval.decide is the person's own decision on a review card, from Caliper App or its "
                          "browser page only.",
                          "origin"));
    // The side chat's conversation is the person's: only the person's own UI
    // reads it, writes to it or answers its agent's permission requests. An
    // agent never writes to its own conversation or answers its own request,
    // a UI piece sends as the origin agent, and the viewer link reads only
    // the blueprint page.
    if (inv.name.rfind("chat.", 0) == 0 && inv.origin != CommandOrigin::ui)
        return CommandResult::failure(
            inv.id, Error(caliper_codes::kCommandNotAllowed,
                          inv.name + " is the person's own side chat, from Caliper App's own UI only.", "origin"));
    // The person's own commands (history.undo and history.redo) are refused
    // to agents before any policy or history work, so they are never journaled.
    if (!entry.descriptor.agents && (inv.origin == CommandOrigin::agent || inv.origin == CommandOrigin::mcp))
        return CommandResult::failure(
            inv.id, Error(caliper_codes::kCommandNotAllowed,
                          inv.name + " is the person's own tool, so an agent cannot run it; to take back a change, "
                                     "send an edit that reverts it, which the person reviews.",
                          "origin"));
    if (!entry.bound())
        return CommandResult::failure(
            inv.id, Error(caliper_codes::kCommandNotBound, inv.name + " is in the command table, but this app has no handler for it yet.",
                          "name"));
    if (wrong_thread(entry.descriptor))
        return CommandResult::failure(
            inv.id, Error(caliper_codes::kCommandWrongThread, inv.name + " runs only on the app's frame thread.", "name"));

    history_.begin_command(inv);
    ApprovalDecision decision;
    std::vector<std::uint64_t> steps;
    ApprovalNote note;
    if (inv.name == "history.undo" || inv.name == "history.redo") {
        // The approval covers the step as it stands when the person asks.
        history_.seal();
        std::tie(decision, steps) = history_decision(inv, inv.name == "history.undo");
    } else {
        decision = ask_policy(entry.descriptor, inv);
        note = ask_notes(entry.descriptor, inv);
    }
    if (decision == ApprovalDecision::deny)
        return finish_refused(inv, entry, caliper_codes::kCommandDenied,
                              note.message.empty() ? inv.name + " was denied by the approval policy." : note.message);
    if (decision == ApprovalDecision::ask) return park(inv, entry, std::move(steps));
    return run(lock, inv, entry, steps, note.allowed_by);
}

CommandResult CommandRegistry::park(const CommandInvocation& inv, const Entry& entry, std::vector<std::uint64_t> steps) {
    if (pending_.size() >= options_.max_pending)
        return CommandResult::failure(
            inv.id, Error(caliper_codes::kCommandTooManyPending,
                          "Too many invocations already wait for the person's approval; try again later.", ""));
    Parked parked;
    parked.approval = "ap-" + std::to_string(next_approval_++);
    parked.invocation = inv;
    parked.requested_at = now_text();
    parked.steps = std::move(steps);
    if (review_) {
        try {
            parked.content = review_(entry.descriptor, inv);
        } catch (...) {
            parked.content = ApprovalContent(nullptr, [] { return false; });
        }
    }
    CommandResult r = CommandResult::failure(
        inv.id, Error(caliper_codes::kCommandNeedsApproval,
                      inv.name + " needs the person's approval. Read the approval event with events.wait for the decision."));
    r.approval = parked.approval;
    approvals_.reset();
    pending_.push_back(std::move(parked));
    if (observer_) pending_.back().publication = observer_(r.approval, inv);
    return r;
}

CommandResult CommandRegistry::finish_refused(const CommandInvocation& inv, const Entry& entry, const std::string& code,
                                              std::string message) {
    if (inv.name == "history.undo" || inv.name == "history.redo")
        journal_history(inv, inv.name == "history.undo", inv.group, {}, false, code);
    else if (record_request(inv, entry.descriptor.mutates))
        journal_do(inv, false, code);
    return CommandResult::failure(inv.id, Error(code, std::move(message), ""));
}

CommandResult CommandRegistry::approve(const std::string& approval_id, bool reissue) {
    return queue_ ? queue_->decide(approval_id, true, reissue) : dispatch_approval(approval_id, reissue);
}

CommandResult CommandRegistry::dispatch_approval(const std::string& approval_id, bool reissue) {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    if (stopped_) return CommandResult::failure({}, Error(caliper_codes::kCommandShutdown, "The session is closed."));
    const auto it = std::find_if(pending_.begin(), pending_.end(),
                                 [&](const Parked& p) { return p.approval == approval_id; });
    if (it == pending_.end())
        return CommandResult::failure(
            "", Error(caliper_codes::kCommandUnknownApproval, "No invocation waits for approval under this id.", approval_id));
    const auto cmd = commands_.find(it->invocation.name);
    if (cmd == commands_.end())
        return cancel_approval(approval_id, Error(caliper_codes::kCommandUnknown, "The command is gone.", approval_id));
    if (wrong_thread(cmd->second.descriptor))
        return CommandResult::failure(it->invocation.id,
                                      Error(caliper_codes::kCommandWrongThread,
                                            it->invocation.name + " runs only on the app's frame thread.", "name"));
    Parked parked = std::move(*it);
    approvals_.reset();
    pending_.erase(it);
    const Entry& entry = cmd->second;
    bool holds = true;
    if (parked.content.validate || check_) {
        try {
            holds = (!parked.content.validate || parked.content.validate()) &&
                    (!check_ || check_(entry.descriptor, parked.invocation));
        } catch (...) {
            holds = false;
        }
    }
    if (!holds) {
        // What the person approved changed while the card waited.
        const auto conflict = [&] {
            return finish_refused(parked.invocation, entry, caliper_codes::kHistoryConflict,
                                  parked.invocation.name +
                                      " was approved for content that changed while the person decided, so it did "
                                      "not run; send it again to have the new content approved.");
        };
        if (!reissue) return finish_approval(parked, ApprovalState::Cancelled, conflict());
        const bool run_start = parked.invocation.name == "run.start";
        const ApprovalDecision again = ask_policy(entry.descriptor, parked.invocation);
        if (run_start) (void)ask_notes(entry.descriptor, parked.invocation);
        if (again == ApprovalDecision::deny)
            return finish_approval(parked, ApprovalState::Cancelled,
                                   finish_refused(parked.invocation, entry, caliper_codes::kCommandDenied,
                                                  parked.invocation.name + " was denied by the approval policy."));
        if (again == ApprovalDecision::ask)
            return finish_approval(parked, ApprovalState::Cancelled, park(parked.invocation, entry, parked.steps));
        // Consent for one interpreter never transfers to a different one.
        if (run_start) return finish_approval(parked, ApprovalState::Cancelled, conflict());
    }
    // Consent and execution are distinct. A save can fail after valid consent.
    // A handler can take time or fail after consent. Remove the request
    // before it starts, while the registry still serializes result reads.
    if (parked.publication) parked.publication->finish(ApprovalState::Allowed, {});
    return store_answer(parked, run(lock, parked.invocation, entry, parked.steps, {}, &parked.content));
}

CommandResult CommandRegistry::deny(const std::string& approval_id) {
    return queue_ ? queue_->decide(approval_id, false, false) : dispatch_denial(approval_id);
}

CommandResult CommandRegistry::dispatch_denial(const std::string& approval_id) {
    return decide(approval_id, ApprovalState::Denied, Error(caliper_codes::kCommandDenied, "The person denied the command."));
}

CommandResult CommandRegistry::cancel_approval(const std::string& approval_id, Error error) {
    if (!error) error = Error(caliper_codes::kCommandCancelled, "The caller cancelled the command.");
    return decide(approval_id, ApprovalState::Cancelled, std::move(error));
}

CommandResult CommandRegistry::decide(const std::string& approval_id, ApprovalState state, Error error) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const auto it = std::find_if(pending_.begin(), pending_.end(),
                                 [&](const Parked& p) { return p.approval == approval_id; });
    if (it == pending_.end())
        return CommandResult::failure(
            "", Error(caliper_codes::kCommandUnknownApproval, "No invocation waits for approval under this id.", approval_id));
    Parked parked = std::move(*it);
    approvals_.reset();
    pending_.erase(it);
    // Only a refusal by the person enters the journal. A cancellation does
    // not decide the permission or apply any part of the command.
    const auto cmd = commands_.find(parked.invocation.name);
    auto result = state == ApprovalState::Denied && cmd != commands_.end()
        ? finish_refused(parked.invocation, cmd->second, error.code, std::move(error.message))
        : CommandResult::failure(parked.invocation.id, std::move(error));
    return finish_approval(parked, state, std::move(result));
}

std::size_t CommandRegistry::cancel_pending() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const auto count = pending_.size();
    while (!pending_.empty()) {
        const auto id = pending_.front().approval;
        cancel_approval(id, stopped_ ? Error(caliper_codes::kCommandShutdown, "The session ended.") : Error{});
    }
    return count;
}

CommandResult CommandRegistry::run(std::unique_lock<std::recursive_mutex>& lock, CommandInvocation& inv, const Entry& entry,
                                   const std::vector<std::uint64_t>& steps, const std::string& allowed_by,
                                   const ApprovalContent* approved) {
    CommandResult result;
    if (inv.name == "history.undo" || inv.name == "history.redo") {
        // The move checks its own results, also the end of a move that is a job.
        return run_history_move(inv, entry, inv.name == "history.undo", steps);
    } else if (inv.name == "history.list") {
        result = run_history_list(inv);
    } else {
        // An immediate command promises its result in this turn, thus it
        // cannot wait for a resource of an open job.
        if (gate_.holder) {
            // A job can wait for files or the writer. A history move changes
            // the meaning of the caller's edit, so it needs a new request.
            const ResourceClaims& all = entry.descriptor.claims;
            const ResourceClaims needs = entry.descriptor.job == JobUse::never
                ? all : ResourceClaims{}.with(Resource::history, all.mode(Resource::history));
            if (const auto held = gate_.holder(needs)) return CommandResult::busy(inv.id, held->job, held->resource);
        }
        // Only a session drain can run a bound handler. Approval and history
        // readers need the registry lock for publication, not for the handler.
        if (queue_) lock.unlock();
        CommandOutput out = call(entry, inv, false, approved, allowed_by);
        if (queue_) lock.lock();
        if (out.read) {
            if (!queue_ || !queue_->can_suspend_read() || entry.descriptor.effect != CommandEffect::read)
                return CommandResult::failure(inv.id, Error(caliper_codes::kCommandBusy,
                    "Submit the read to the frame queue."));
            auto& item = *queue_->current_read_;
            item.invocation = inv;
            item.ready = out.read->ready;
            item.resume = [this, command = inv, allowed_by, read = std::move(out.read)]() mutable
                -> std::optional<CommandResult> {
                HandlerScope scope;
                CommandOutput reply;
                try {
                    auto next = read->resume();
                    if (!next) return std::nullopt;
                    reply = std::move(*next);
                } catch (...) {
                    reply = CommandOutput::fail(Error(caliper_codes::kCommandHandlerFailed,
                        "The display could not finish " + command.name + ".", command.name));
                }
                std::lock_guard guard(mutex_);
                return complete(command, commands_.at(command.name), allowed_by, std::move(reply));
            };
            return {};  // The drain keeps the promise and consumes the result of resume().
        }
        // The row promises its result in this drain turn, and its callers
        // read that result from the response. They would not follow a job.
        if (out.start && entry.descriptor.job == JobUse::never)
            out = refused_start(inv.name);
        if (out.start) {
            // The card and its arguments can leave the registry before the reply.
            result = out.start([this, command = inv, allowed_by](CommandOutput reply) mutable {
                std::lock_guard<std::recursive_mutex> lock(mutex_);
                return complete(command, commands_.at(command.name), allowed_by, std::move(reply));
            });
        } else {
            return complete(inv, entry, allowed_by, std::move(out));
        }
    }
    if (result.ok && options_.check_results)
        if (Error err = validate_command_value(entry.descriptor.result, command_result_value(result), "result")) {
            err.code = caliper_codes::kCommandInvalidResult;
            return CommandResult::failure(inv.id, err);
        }
    return result;
}

CommandResult CommandRegistry::complete(CommandInvocation& inv, const Entry& entry, const std::string& allowed_by,
                                         CommandOutput out) {
    CommandResult result;
    {
        const bool changed = entry.descriptor.mutates && !out.no_effect;
        if (changed && !out.error) history_.group_edit(inv);
        if (!out.error && !out.follow_ups.empty()) {
            result = run_follow_ups(inv, entry, out);
            if (history_observer_) history_observer_(true);
            return result;
        }
        // What the journal and the redo record keep: the arguments as the
        // handler completed them, when it did. When out-of-band binary buffers
        // are attached and no explicit recorded_args were supplied, summarize
        // their byte counts instead of dropping or expanding them.
        CommandInvocation recorded_inv;
        bool use_recorded = false;
        if (!out.recorded_args.is_null()) {
            recorded_inv = inv;
            recorded_inv.args = out.recorded_args;
            recorded_inv.buffers.clear();
            use_recorded = true;
        } else if (!inv.buffers.empty()) {
            recorded_inv = inv;
            nlohmann::json summary = nlohmann::json::object();
            for (const auto& [k, bytes] : inv.buffers) {
                summary[k] = bytes ? bytes->size() : std::size_t(0);
            }
            if (!recorded_inv.args.is_object())
                recorded_inv.args = nlohmann::json::object();
            recorded_inv.args["_buffer_bytes"] = std::move(summary);
            recorded_inv.buffers.clear();
            use_recorded = true;
        }
        const CommandInvocation& kept = use_recorded ? recorded_inv : inv;
        const bool journal_this = record_request(inv, changed);
        if (out.error) {
            if (journal_this) journal_do(kept, false, out.error.code, allowed_by);
            result = CommandResult::failure(inv.id, out.error);
            result.approval = std::move(out.approval);
            return result;
        }
        const std::uint64_t seq = journal_this ? journal_do(kept, true, {}, allowed_by) : 0;
        const bool history_changed = changed && (!out.undo.kind.empty() || history_.can_redo());
        if (changed) {
            if (out.undo.kind.empty()) {
                history_.pass_by();
            } else {
                HistoryRecord record;
                record.invocation = kept;
                record.destructive = entry.descriptor.destructive;
                record.undo = std::move(out.undo);
                if (seq) record.seqs.push_back(seq);
                record.last = options_.steady_now();
                history_.record(std::move(record), now_text());
            }
        }
        if (entry.descriptor.mutates && history_observer_) history_observer_(history_changed);
        result = CommandResult::success(inv.id, std::move(out.result));
        result.deferred = std::move(out.deferred);
    }
    const auto& schema = entry.descriptor.job_result.is_null() ? entry.descriptor.result : entry.descriptor.job_result;
    if (result.ok && options_.check_results) {
        if (result.deferred) {
            // Validation belongs to the writer too. A drain must never encode a frame.
            struct Checked final : DeferredResult {
                std::shared_ptr<const DeferredResult> source;
                json schema;

                bool ready() const override { return source->ready(); }
                void cancel() const override { source->cancel(); }
                std::optional<json> try_write(Error& error) const override {
                    auto value = source->try_write(error);
                    if (value) check(*value, error);
                    return value;
                }
                json write(Error& error) const override {
                    auto value = source->write(error);
                    check(value, error);
                    return value;
                }
                std::string write_text(Error& error) const override {
                    auto text = source->write_text(error);
                    if (!error) check(json::parse(text), error);
                    return text;
                }
                void check(const json& value, Error& error) const {
                    if (!error) {
                        error = validate_command_value(schema, value, "result");
                        if (error) error.code = caliper_codes::kCommandInvalidResult;
                    }
                }
            };
            auto checked = std::make_shared<Checked>();
            checked->source = std::move(result.deferred);
            checked->schema = schema;
            result.deferred = std::move(checked);
        } else if (Error err = validate_command_value(schema, result.result(), "result")) {
            err.code = caliper_codes::kCommandInvalidResult;
            return CommandResult::failure(inv.id, err);
        }
    }
    return result;
}

CommandResult CommandRegistry::run_follow_ups(const CommandInvocation& inv, const Entry& entry, CommandOutput& out) {
    const bool journal_parent = record_request(inv, entry.descriptor.mutates);
    auto fail = [&](Error e) {
        if (journal_parent) journal_do(inv, false, e.code);
        return CommandResult::failure(inv.id, std::move(e));
    };
    auto bad = [&](std::size_t k, const std::string& why) {
        return fail(Error(caliper_codes::kCommandHandlerFailed,
                          "The handler of " + inv.name + " returned a follow-up that cannot run: " + why,
                          "follow_ups[" + std::to_string(k) + "]"));
    };
    // Every follow-up is checked before any runs.
    std::vector<CommandInvocation>& subs = out.follow_ups;
    std::vector<const Entry*> entries;
    const std::string group = subs.front().group;
    if (group.empty()) return bad(0, "the follow-ups share one non-empty group.");
    for (std::size_t k = 0; k < subs.size(); ++k) {
        CommandInvocation& sub = subs[k];
        sub.id = inv.id.substr(0, 112) + "." + std::to_string(k + 1);
        if (sub.args.is_null()) sub.args = json::object();
        if (sub.group != group) return bad(k, "the follow-ups share one non-empty group.");
        if (Error err = check_command_invocation(sub)) return bad(k, err.message);
        const auto it = commands_.find(sub.name);
        if (it == commands_.end() || !it->second.bound()) return bad(k, sub.name + " is not a bound command.");
        const CommandDescriptor& d = it->second.descriptor;
        drop_null_optional_args(d.args, &sub.args);
        if (!d.mutates || d.destructive || is_history(sub.name))
            return bad(k, sub.name + " does not mutate, is destructive or is a history command.");
        if (Error err = validate_command_value(d.args, sub.args, "args")) return bad(k, err.where + ": " + err.message);
        if (wrong_thread(d)) return bad(k, sub.name + " runs only on the app's frame thread.");
        if (d.job == JobUse::always) return bad(k, sub.name + " is a job, and a follow-up ends in this turn.");
        entries.push_back(&it->second);
    }
    std::vector<CommandOutput> outs;
    for (std::size_t k = 0; k < subs.size(); ++k) {
        CommandOutput o = call(*entries[k], subs[k], false);
        // The response of the parent is the only receipt of a follow-up, and
        // it promises that each follow-up has ended.
        if (o.start) o = refused_start(subs[k].name);
        if (o.error) {
            // Undo the follow-ups that ran, newest first, so that a failed
            // invocation changes nothing.
            for (std::size_t j = outs.size(); j-- > 0;) {
                if (outs[j].no_effect || outs[j].undo.kind.empty()) continue;
                HistoryRecord r;
                r.invocation = subs[j];
                r.undo = std::move(outs[j].undo);
                if (Error again = apply_record(r, true)) {
                    history_.clear();
                    return fail(Error(caliper_codes::kHistoryInconsistent,
                                      subs[k].name + " failed (" + o.error.message + "), and undoing " + subs[j].name +
                                          " to roll it back failed too (" + again.message +
                                          "). The history was cleared; the workspace may be partly changed.",
                                      subs[k].name));
                }
            }
            Error e = o.error;
            e.message = subs[k].name + " failed: " + e.message;
            return fail(std::move(e));
        }
        outs.push_back(std::move(o));
    }
    if (journal_parent) journal_do(inv, true, {});
    history_.seal();
    for (std::size_t k = 0; k < subs.size(); ++k) {
        CommandOutput& o = outs[k];
        if (o.no_effect) continue;  // a follow-up that changed nothing is a read
        const std::uint64_t seq = journal_do(subs[k], true, {});
        if (o.undo.kind.empty()) {
            history_.pass_by();
            continue;
        }
        HistoryRecord record;
        record.invocation = subs[k];
        record.invocation.agent_turn = inv.agent_turn;
        record.destructive = false;
        record.undo = std::move(o.undo);
        if (seq) record.seqs.push_back(seq);
        record.last = options_.steady_now();
        history_.record(std::move(record), now_text());
    }
    CommandResult result = CommandResult::success(inv.id, std::move(out.result));
    result.deferred = std::move(out.deferred);
    if (options_.check_results)
        if (Error err = validate_command_value(entry.descriptor.result, command_result_value(result), "result")) {
            err.code = caliper_codes::kCommandInvalidResult;
            return CommandResult::failure(inv.id, err);
        }
    return result;
}

std::pair<ApprovalDecision, std::vector<std::uint64_t>> CommandRegistry::history_decision(const CommandInvocation& inv,
                                                                                          bool undo) {
    const auto& stack = undo ? history_.undo_stack() : history_.redo_stack();
    const std::size_t n = std::min(steps_arg(inv.args, 1), stack.size());
    ApprovalDecision decision = ApprovalDecision::allow;
    std::vector<std::uint64_t> ids;
    for (std::size_t i = 0; i < n; ++i) {
        const HistoryStep& step = stack[stack.size() - 1 - i];
        ids.push_back(step.id);
        for (const auto& record : step.records) {
            if (!record.destructive) continue;
            const auto it = commands_.find(record.invocation.name);
            if (it == commands_.end()) continue;
            CommandInvocation as = inv;
            as.name = record.invocation.name;
            as.args = record.invocation.args;
            decision = stricter(decision, ask_policy(it->second.descriptor, as));
        }
    }
    return {decision, ids};
}

Error CommandRegistry::apply_record(HistoryRecord& record, bool undo, std::shared_ptr<Document>* pending) {
    const auto handler = undo_handlers_.find(record.undo.kind);
    if (handler == undo_handlers_.end() || !handler->second.apply)
        return Error(undo ? caliper_codes::kHistoryUndoFailed : caliper_codes::kHistoryRedoFailed,
                     "No history handler for " + record.undo.kind + ".", record.invocation.name);
    HandlerScope scope;
    try {
        json& fields = !undo && !record.undo.merged_redo.is_null() ? record.undo.merged_redo : record.undo.fields;
        return handler->second.apply(fields, undo, pending);
    } catch (const std::exception& e) {
        return Error(caliper_codes::kCommandHandlerFailed, e.what(), record.invocation.name);
    } catch (...) {
        return Error(caliper_codes::kCommandHandlerFailed, "The history handler threw a non-standard exception.",
                     record.invocation.name);
    }
}

// One history move, across the turns of the drain. An immediate move ends in
// its first turn. A move that is a job continues after each worker leg.
struct CommandRegistry::Move {
    CommandInvocation inv;
    bool undo = false;
    std::size_t want = 1;
    bool ended = false;
    std::size_t done = 0;
    json summaries = json::array();
    // The top step: how many of its records moved, in the order of the move.
    std::size_t at = 0;
    // A record failed. The records that moved go back, the newest first.
    bool rollback = false;
    Error fault;
    std::string fault_command;
    bool fault_as_is = false;
    bool keep_redo = false;

    // The move and its current worker pass this batch back and forth. A
    // document or file record between two loader records leaves it open.
    struct StoreBatch {
        std::size_t record = 0;
        std::vector<std::any> changes;
        bool closed = false;
        Error rollback_error;

        void settle(StoreWriter* writer, const FinishRedo& finish, UndoWorked& worked, bool last) {
            if (worked.error) {
                rollback_error = finish(writer, false, {}).error;
            } else {
                changes.push_back(std::move(worked.data));
                worked.data.reset();
                if (!last) return;
                worked = finish(writer, true, changes);
            }
            closed = true;
        }
    };
    std::shared_ptr<StoreBatch> staged;
    std::shared_ptr<Document> pending;
    std::size_t first_pending = 0;
    bool finishing = false;
    std::shared_ptr<UndoWorked> leg;  // The worker part in flight.
};

JobLeg CommandRegistry::advance_move(Move& m, JobControl* control, const Error& worker_fault, CommandResult& result) {
    const bool undo = m.undo;
    // `moved` says that the history changed: a step moved or was dropped.
    const auto end = [&](CommandResult r, bool moved) {
        m.ended = true;
        result = std::move(r);
        if (history_observer_) history_observer_(moved);
        return JobLeg{};
    };
    const auto before = [&](Error& err) {
        if (m.done > 0)
            err.message += " " + std::to_string(m.done) + (m.done == 1 ? " step was " : " steps were ") +
                           (undo ? "undone" : "redone") + " before it.";
    };
    // The record at one position of the top step, in the order of the move.
    const auto record_at = [&](HistoryStep& step, std::size_t position) -> HistoryRecord& {
        const std::size_t n = step.records.size();
        return step.records.edit()[undo ? n - 1 - position : position];
    };
    // Takes the outcome of one record. False when the move has ended.
    const auto settle = [&](HistoryStep& step, HistoryRecord& record, Error err) {
        if (m.rollback) {
            if (!err) {
                --m.at;
                return true;
            }
            const std::string group = step.group;
            // Clearing the history destroys both the step and the failed record.
            const std::string rollback_command = record.invocation.name;
            history_.clear();
            journal_history(m.inv, undo, group, {}, false, caliper_codes::kHistoryInconsistent);
            end(CommandResult::failure(m.inv.id, Error(caliper_codes::kHistoryInconsistent,
                std::string("The ") + (undo ? "undo" : "redo") + " of " + m.fault_command + " failed (" +
                    m.fault.message + "), and " + (undo ? "redoing " : "undoing ") + rollback_command +
                    " to roll it back failed too (" + err.message +
                    "). The history was cleared; the workspace may be partly changed.",
                m.fault_command)), true);
            return false;
        }
        if (!err) {
            ++m.at;
            return true;
        }
        // A cancellation before the commit point changed nothing, thus the
        // history stays whole. The commit point is the first record of a job.
        if (control && control->cancelled() && m.at == 0) {
            Error cancelled(caliper_codes::kCommandCancelled, "The job was cancelled.", m.inv.name);
            before(cancelled);
            journal_history(m.inv, undo, step.group, {}, false, cancelled.code);
            end(CommandResult::failure(m.inv.id, std::move(cancelled)), m.done > 0);
            return false;
        }
        m.fault = std::move(err);
        m.fault_command = record.invocation.name;
        m.fault_as_is = undo && m.fault.code == caliper_codes::kHistoryConflict &&
                        record.undo.kind == UndoRecord::kBlueprintChange && record.merged > 1;
        m.rollback = true;
        return true;
    };

    if (m.leg) {
        HistoryStep* step = undo ? history_.top_undo() : history_.top_redo();
        const bool reverse = m.rollback;
        const bool finishing = std::exchange(m.finishing, false);
        const auto position = finishing ? m.staged->record : (reverse ? m.at - 1 : m.at);
        HistoryRecord& record = record_at(*step, position);
        const bool record_undo = undo != reverse;
        Error err = worker_fault ? worker_fault : m.leg->error;
        const bool batch_ended = m.staged && (finishing || m.staged->closed);
        const bool committed = batch_ended && !worker_fault && m.leg->data.has_value();
        if (batch_ended) {
            auto batch = std::move(m.staged);
            m.keep_redo = !undo && !worker_fault && m.leg->keep_redo;
            if (batch->rollback_error) {
                // Report both failures through the usual rollback path.
                if (!reverse && !settle(*step, record, std::move(err))) return {};
                err = std::move(batch->rollback_error);
            }
        }
        const auto binding = undo_handlers_.find(record.undo.kind);
        // Data beside a fault means a change that is half made. Its state
        // change still runs, and the fault of the worker part stays.
        if (!worker_fault && m.leg->data.has_value() && binding != undo_handlers_.end() && binding->second.drain) {
            HandlerScope scope;
            json& fields = !record_undo && !record.undo.merged_redo.is_null() ? record.undo.merged_redo : record.undo.fields;
            try {
                Error applied = binding->second.drain(fields, record_undo, m.leg->data, m.pending);
                if (!err) err = std::move(applied);
            } catch (const std::exception& e) {
                err = Error(caliper_codes::kCommandHandlerFailed, e.what(), record.invocation.name);
            } catch (...) {
                err = Error(caliper_codes::kCommandHandlerFailed, "The history handler threw a non-standard exception.",
                            record.invocation.name);
            }
        }
        m.leg.reset();
        if (committed && err) {
            // A rollback cannot undo the committed rows or the files already in place.
            err.code = caliper_codes::kHistoryInconsistent;
            err.message += " The database committed the loader changes. Caliper cleared the history.";
            before(err);
            journal_history(m.inv, undo, step->group, {}, false, err.code);
            history_.clear();
            return end(CommandResult::failure(m.inv.id, std::move(err)), true);
        }
        // A separate finish has no record of its own to advance or reverse.
        if ((!finishing || err) && !settle(*step, record, std::move(err))) return {};
    }

    for (;;) {
        HistoryStep* step = undo ? history_.top_undo() : history_.top_redo();
        if (m.done == m.want || !step) {
            if (m.done == 0)
                return end(CommandResult::failure(
                    m.inv.id, Error(undo ? caliper_codes::kHistoryNothingToUndo : caliper_codes::kHistoryNothingToRedo,
                                    undo ? "There is nothing to undo." : "There is nothing to redo.", "")), false);
            return end(CommandResult::success(m.inv.id, json{{cmd::HistoryUndoResult::kSteps, m.summaries},
                                                             {cmd::HistoryUndoResult::kCanUndo, history_.can_undo()},
                                                             {cmd::HistoryUndoResult::kCanRedo, history_.can_redo()}}), true);
        }
        // Only a mixed step that ends outside the store or a worker
        // exception can leave a transaction open at the end of the step.
        if (m.staged && (m.rollback || m.at == step->records.size())) {
            const auto& binding = undo_handlers_.at(record_at(*step, m.staged->record).undo.kind);
            m.finishing = true;
            m.leg = std::make_shared<UndoWorked>();
            return [finish = binding.finish, batch = m.staged, publish = !m.rollback,
                    worked = m.leg](JobControl&, StoreWriter* writer) {
                *worked = finish(writer, publish, batch->changes);
            };
        }
        if (!m.rollback && m.at == step->records.size()) {
            // The whole step moved. Only now does the history move.
            m.summaries.push_back(history_step_summary_to_json(CommandHistory::summarize(*step)));
            const std::string group = step->group;
            std::vector<std::uint64_t> seqs = step->seqs();
            if (undo)
                history_.undone();
            else
                history_.redone();
            journal_history(m.inv, undo, group, std::move(seqs), true, {});
            ++m.done;
            m.at = 0;
            continue;
        }
        if (m.rollback && m.at == 0) {
            // The step is as it was before the move. Report the first fault.
            Error err = std::move(m.fault);
            if (m.keep_redo) {
                before(err);
                journal_history(m.inv, undo, step->group, {}, false, err.code);
                return end(CommandResult::failure(m.inv.id, std::move(err)), m.done > 0);
            }
            if (!m.fault_as_is)
                err = Error(undo ? caliper_codes::kHistoryUndoFailed : caliper_codes::kHistoryRedoFailed,
                            std::string("The ") + (undo ? "undo" : "redo") + " of " + m.fault_command +
                                " failed: " + err.message,
                            m.fault_command);
            const std::string group = step->group;
            if (undo) {
                history_.clear_undo();
                err.message += " The step and every older step were dropped from the history.";
            } else {
                history_.clear_redo();
                err.message += " The step and every step after it were dropped from the history.";
            }
            before(err);
            journal_history(m.inv, undo, group, {}, false, err.code);
            return end(CommandResult::failure(m.inv.id, std::move(err)), true);
        }
        const bool reverse = m.rollback;
        // Reverse private edits on their own document. Earlier records
        // changed the open document and must reverse there.
        if (reverse && m.at == m.first_pending) m.pending.reset();
        HistoryRecord& record = record_at(*step, reverse ? m.at - 1 : m.at);
        const bool record_undo = undo != reverse;
        const auto binding = undo_handlers_.find(record.undo.kind);
        if (binding != undo_handlers_.end() && binding->second.work) {
            if (!undo && reverse && binding->second.finish) {
                --m.at;  // The store already discarded this record with its batch.
                continue;
            }
            if (!control) {
                // A registry with no session has no worker for this record.
                if (!settle(*step, record, Error(caliper_codes::kCommandNotBound,
                        "The history record " + record.undo.kind + " needs the job worker of a session.",
                        record.invocation.name)))
                    return {};
                continue;
            }
            m.leg = std::make_shared<UndoWorked>();
            const json& fields = !record_undo && !record.undo.merged_redo.is_null() ? record.undo.merged_redo : record.undo.fields;
            FinishRedo finish = record_undo ? FinishRedo{} : binding->second.finish;
            if (finish) {
                if (!m.staged) m.staged = std::make_shared<Move::StoreBatch>();
                m.staged->record = reverse ? m.at - 1 : m.at;
            }
            // A redo that compensates a failed undo stands alone. Otherwise
            // the last record publishes the step in the worker that ran it.
            const bool last = reverse || m.at + 1 == step->records.size();
            return [work = binding->second.work, fields, record_undo, worked = m.leg, last,
                    finish = std::move(finish), batch = m.staged](JobControl& control, StoreWriter* writer) {
                *worked = work(fields, record_undo, control, writer);
                if (finish) batch->settle(writer, finish, *worked, last);
            };
        }
        // The first record of a job is its commit point, also when the
        // drain applies it.
        const bool had_pending = bool(m.pending);
        Error err = control && !control->commit()
            ? Error(caliper_codes::kCommandCancelled, "The job was cancelled.", m.inv.name)
            : apply_record(record, record_undo, m.staged || m.pending ? &m.pending : nullptr);
        if (!had_pending && m.pending) m.first_pending = m.at;
        if (!settle(*step, record, std::move(err))) return {};
    }
}

CommandResult CommandRegistry::run_history_move(const CommandInvocation& inv, const Entry& entry, bool undo,
                                                const std::vector<std::uint64_t>& expected) {
    const auto& stack = undo ? history_.undo_stack() : history_.redo_stack();
    if ((inv.expected_history_step && (stack.empty() || stack.back().id != *inv.expected_history_step)) ||
        (!inv.expected_history_group.empty() &&
         (stack.empty() || stack.back().origin != inv.origin || stack.back().group != inv.expected_history_group ||
          stack.back().count() != 1)))
        return CommandResult::failure(inv.id, Error(caliper_codes::kHistoryConflict,
                                                   "The change is no longer the last one."));
    // An approved history command checks that the steps it was approved for
    // are still the ones on top.
    for (std::size_t i = 0; i < expected.size(); ++i)
        if (i >= stack.size() || stack[stack.size() - 1 - i].id != expected[i])
            return CommandResult::failure(
                inv.id, Error(caliper_codes::kHistoryChanged,
                              "The history changed while the request waited for approval; list it and ask again.", ""));

    auto move = std::make_shared<Move>();
    move->inv = inv;
    move->undo = undo;
    move->want = steps_arg(inv.args, 1);
    // Read the complete move before its first write. Its records decide if
    // the move needs a worker and which resources it claims, so that no
    // conflict can stop the move after half a group.
    ResourceClaims claims = entry.descriptor.claims;
    bool worker = false;
    for (std::size_t i = 0; i < std::min(move->want, stack.size()); ++i) {
        const HistoryStep& step = stack[stack.size() - 1 - i];
        for (const auto& record : step.records) {
            const auto binding = undo_handlers_.find(record.undo.kind);
            if (binding == undo_handlers_.end() || !binding->second.work) continue;
            worker = true;
            claims = claims.merged(binding->second.claims);
        }
    }
    const auto checked = [this, schema = entry.descriptor.job_result](CommandResult result) {
        if (result.ok && options_.check_results)
            if (Error err = validate_command_value(schema, result.result(), "result")) {
                err.code = caliper_codes::kCommandInvalidResult;
                return CommandResult::failure(result.id, err);
            }
        return result;
    };
    if (!worker || !gate_.job) {
        if (gate_.holder)
            if (const auto held = gate_.holder(claims)) return CommandResult::busy(inv.id, held->job, held->resource);
        CommandResult result;
        advance_move(*move, nullptr, {}, result);
        return checked(std::move(result));
    }
    // The job holds the history across its turns, thus no other command
    // can file a step or move the history until its reply. The move does not
    // wait behind an open job, because the reply of that job can file a step
    // above the steps that the caller asked for.
    claims = claims.with(Resource::history, ClaimMode::exclusive);
    if (gate_.holder)
        if (const auto held = gate_.holder(claims)) return CommandResult::busy(inv.id, held->job, held->resource);
    CommandOutput out = gate_.job(CommandContext{inv, entry.descriptor}, claims,
        [this, move](JobControl& control, const Error& fault) -> JobStep {
            std::lock_guard<std::recursive_mutex> lock(mutex_);
            CommandResult result;
            if (JobLeg leg = advance_move(*move, &control, fault, result)) return {std::move(leg), {}};
            return {{}, result.ok ? CommandOutput::ok(result.result()) : CommandOutput::fail(result.error)};
        });
    return out.start([this, move, checked](CommandOutput reply) {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        // A job that ended before its first turn, such as a cancelled one,
        // gets its journal line here.
        if (!move->ended && reply.error)
            journal_history(move->inv, move->undo, move->inv.group, {}, false, reply.error.code);
        return checked(reply.error ? CommandResult::failure(move->inv.id, reply.error)
                                   : CommandResult::success(move->inv.id, std::move(reply.result)));
    });
}

CommandResult CommandRegistry::run_history_list(const CommandInvocation& inv) {
    std::size_t limit = 50;
    if (inv.args.contains("limit") && inv.args["limit"].is_number())
        limit = static_cast<std::size_t>(inv.args["limit"].get<double>());
    json undo = json::array();
    json redo = json::array();
    for (const auto& s : history_.undo_summaries(limit)) undo.push_back(history_step_summary_to_json(s));
    for (const auto& s : history_.redo_summaries(limit)) redo.push_back(history_step_summary_to_json(s));
    return CommandResult::success(inv.id, json{{cmd::HistoryListResult::kUndo, undo},
                                               {cmd::HistoryListResult::kRedo, redo},
                                               {cmd::HistoryListResult::kCanUndo, history_.can_undo()},
                                               {cmd::HistoryListResult::kCanRedo, history_.can_redo()}});
}

}  // namespace caliper_builder
