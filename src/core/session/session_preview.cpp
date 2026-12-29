// session_preview.cpp: blueprint-edit review and stacked preview command handlers
// of Session::Impl (session_internal.h).
#include "protocol/caliper_codes.gen.h"
#include <core/command_keys.gen.h>
#include "core/session/session_internal.h"

#include <algorithm>

namespace caliper_builder {

namespace {

using nlohmann::json;
using namespace session_detail;
using namespace session_internal;

}  // namespace

// ---- review of blueprint edits --------------------------------------------------

bool Session::Impl::review_for(CommandOrigin o) const { return review_on[static_cast<std::size_t>(o)].load(); }

// The lines a change removes and adds, in order, without the line numbers
// and the context of a unified diff, so that the same change made on a
// blueprint that changed elsewhere compares equal.
std::string Session::Impl::change_lines(const std::string& before, const std::string& after) {
    const std::string diff = unified_line_diff(before, after, "a", "b", 0);
    std::string out;
    std::size_t start = 0;
    int line = 0;
    while (start < diff.size()) {
        std::size_t end = diff.find('\n', start);
        if (end == std::string::npos) end = diff.size();
        const std::string_view l(diff.data() + start, end - start);
        if (++line > 2 && l.rfind("@@", 0) != 0) {
            out.append(l);
            out += '\n';
        }
        start = end + 1;
    }
    return out;
}

// The change that an invocation makes to the open blueprint, worked out without a write, or no
// value when it changes nothing there or fails. Its caller holds doc_mutex and has an open blueprint.
std::optional<Session::Impl::ProposedEdit> Session::Impl::proposed_edit(const CommandInvocation& inv) {
    if (is_blueprint_edit_command(inv.name)) {
        json args = inv.args;
        BlueprintEdit e = edit_blueprint(doc->blueprint, inv.name, args);
        if (e.error || e.blueprint == doc->blueprint) return std::nullopt;
        std::vector<blueprint::Diagnostic> warnings = std::move(e.warnings);
        for (blueprint::Diagnostic& d : lint_blueprint_ui(checks, PieceLibrary::builtin(), workspace, e.blueprint)) {
            if (d.code != caliper_codes::kPieceUiLintEmptyPanel && d.code != caliper_codes::kPieceUiLintBakedData &&
                d.code != caliper_codes::kPieceUiLintUnreadableText)
                warnings.push_back(std::move(d));
        }
        return ProposedEdit{std::move(e.blueprint), warnings_json(warnings), {}};
    }
    // piece.update without base_version moves no pin, thus it needs no check here.
    const bool update = inv.name == "piece.update" && inv.args.contains("base_version");
    if (!update && inv.name != "piece.save") return std::nullopt;
    PieceEdit e = update ? plan_piece_update(checks, workspace, PieceLibrary::builtin(), doc->blueprint, inv.args, resolver())
                         : plan_piece_save(checks, workspace, doc->blueprint, inv.args);
    if (e.error || e.after == doc->blueprint) return std::nullopt;
    std::string files = piece_files_diff(e);
    return ProposedEdit{std::move(e.after), std::move(e.result["messages"]), std::move(files)};
}

// The review of an invocation, or null when it needs none: review is off
// for its origin, it is a dry run or names a preview, or it would fail or
// leave the open blueprint as it is. A review is kept for the handler, which
// runs the edit only as it was shown.
json Session::Impl::review_of(const CommandInvocation& inv) {
    if (!review_for(inv.origin) || !inv.preview.empty() || bool_arg(inv.args, "dry_run", false)) return nullptr;
    Reviewed kept;
    json review;
    {
        std::lock_guard<std::mutex> lock(doc_mutex);
        if (!doc) return nullptr;
        std::optional<ProposedEdit> e = proposed_edit(inv);
        if (!e) return nullptr;
        const std::string before = blueprint::to_toml(doc->blueprint);
        const std::string after = blueprint::to_toml(e->after);
        const std::string label = blueprint_label();
        review = {{"diff", unified_line_diff(before, after, "a/" + label, "b/" + label) + e->files_diff},
                  {"warnings", std::move(e->warnings)}};
        kept = Reviewed{invocation_key(inv), doc->id, change_lines(before, after)};
    }
    reviewed.push_back(std::move(kept));
    while (reviewed.size() > 256) reviewed.pop_front();
    last_review = {invocation_key(inv), review};
    return review;
}

// What the registry keeps with a parked invocation.
ApprovalContent Session::Impl::parked_review(const CommandInvocation& inv) {
    if (inv.name == "run.start") {
        ModelRunner* runner = model_runner.load();
        if (!runner) return ApprovalContent(nullptr, [] { return false; });
        // The card names the Python that the start will use, and a shipped start does not use the workspace's.
        const bool shipped = starts_shipped(inv);
        const RunInterpreter choice = runner->interpreter(shipped);
        const auto files = [this, args = inv.args, interpreter = choice.path] {
            return run_start_identity(interpreter, run_script_path(args, workspace));
        };
        const std::string identity = files();
        json review = {{"interpreter", {{"path", choice.path}, {"source", choice.source}}}};
        if (shipped) review["shipped"] = true;
        ApprovalContent content(std::move(review), [this, inv, shipped, choice, files, identity] {
            ModelRunner* current = model_runner.load();
            // The handler refuses a script that cannot start and states why.
            if (current && runner_precheck(inv, current, workspace)) return true;
            return current && !identity.empty() && starts_shipped(inv) == shipped &&
                   current->interpreter(shipped) == choice && files() == identity;
        });
        content.digest = identity;
        return content;
    }
    if (inv.name == "app.launch") {
        // The card names the library, and it holds only for that file as it is
        // now. Another copy of the instrument or a new build needs a new card.
        const auto library = started_library(inv);
        return ApprovalContent({{"library", run_review_path_text(library.value_or(""))}},
                               [this, inv, asked = library.has_value(), file = ReviewedFile(library.value_or(""))] {
            const auto now = started_library(inv);
            return asked && now && file.same(*now);
        });
    }

    if (last_review.first != invocation_key(inv)) {
        const bool needs_binding = inv.name == "instrument.copy" || inv.name == "instrument.rename" ||
                                   inv.name == "instrument.remove" || inv.name == "instrument.save" ||
                                   replaces_document(inv.name);
        if (needs_binding) return ApprovalContent(nullptr, [] { return false; });
        return {};
    }
    ApprovalContent out = std::move(last_review.second);
    last_review = {};
    return out;
}

std::optional<Session::Impl::Reviewed> Session::Impl::take_reviewed(const CommandInvocation& inv) {
    const std::string key = invocation_key(inv);
    const auto it = std::find_if(reviewed.begin(), reviewed.end(), [&](const Reviewed& r) { return r.key == key; });
    if (it == reviewed.end()) return std::nullopt;
    Reviewed out = std::move(*it);
    reviewed.erase(it);
    return out;
}

// Why an edit that the person was shown does not apply as it was shown, or no
// error: another blueprint is open, the edit fails now with `failed`, or the
// blueprint `after` it holds another change. The caller holds doc_mutex.
Error Session::Impl::reviewed_conflict(const Reviewed& shown, const Error& failed,
                                       const blueprint::Blueprint& after) const {
    if (!doc || doc->id != shown.doc)
        return Error(caliper_codes::kHistoryConflict,
                     "Another blueprint was opened after the person was shown this change, so it was not applied; read "
                     "the open blueprint and send the edit again.");
    if (failed)
        return Error(caliper_codes::kHistoryConflict,
                     "The open blueprint or a saved piece changed after the person was shown this change, and it no longer applies: " +
                         failed.message + " (" + failed.code + ")",
                     failed.where);
    if (change_lines(blueprint::to_toml(doc->blueprint), blueprint::to_toml(after)) != shown.change)
        return Error(caliper_codes::kHistoryConflict,
                     "The open blueprint or a saved piece changed after the person was shown this change, and the "
                     "change it would make now differs from the one they approved, so it was not applied; read the "
                     "open blueprint and send the edit again.");
    return {};
}

CommandOutput Session::Impl::review_status(const CommandContext& ctx) {
    const CommandOrigin o = ctx.invocation.origin;
    return CommandOutput::ok(
        {{"origin", command_origin_name(o)}, {"blueprint_edits", review_for(o)}, {"destructive", !user_origin(o)}});
}

CommandOutput Session::Impl::approval_cancel(const CommandContext& ctx) {
    const auto& caller = ctx.invocation;
    const auto id = str_arg(caller.args, "approval");
    // The registry holds its invocation lock across the ownership check and
    // withdrawal. A second decision cannot take the card between them.
    for (const auto& card : registry->pending_approvals()) {
        if (card.approval != id) continue;
        if (!CommandOwner(card.invocation).allows(caller))
            return fail(caliper_codes::kCommandNotAllowed, "Only the caller or the person can cancel this request.",
                        "args.approval");
        registry->cancel_approval(id);
        return CommandOutput::ok({{"approval", id}});
    }
    return fail(caliper_codes::kCommandUnknownApproval, "No command waits for approval under this ID.", "args.approval");
}

CommandOutput Session::Impl::approval_result(const CommandContext& ctx) {
    return registry->approval_result(str_arg(ctx.invocation.args, "approval"), ctx.invocation);
}

// The person's Approve or Deny on one card, from the app's own UI or its
// browser session (the registry refuses every other origin). The browser
// page (client browser) decides only the card of a run start or fork that it
// asked for itself, on the same connection; every other card, an agent's loader
// run, an instrument write or an edit's review included, stays the app's. It
// takes the path of the card's buttons: the queue runs the decision at its
// next drain, so this handler, which runs inside a drain, never runs another
// command itself. The registry stores the response for approval.result.
CommandOutput Session::Impl::approval_decide(const CommandContext& ctx) {
    const std::string approval = str_arg(ctx.invocation.args, "approval");
    const std::string decision = str_arg(ctx.invocation.args, "decision");
    const std::vector<PendingApproval> waiting = registry->pending_approvals();
    const auto card = std::find_if(waiting.begin(), waiting.end(), [&](const PendingApproval& p) { return p.approval == approval; });
    if (card == waiting.end())
        return fail(caliper_codes::kCommandUnknownApproval, "No command waits for approval under this id.", "args.approval");
    if (ctx.invocation.client == "browser" && !browser_owns_run_approval(*card, ctx.invocation.connection))
        return fail(caliper_codes::kCommandNotAllowed,
                    "The browser page decides only the run starts and forks that it asked for; the person decides "
                    "this card in Caliper App.",
                    "args.approval");
    if (decision == "approve") queue->approve(approval);
    else queue->deny(approval);
    return CommandOutput::ok({{"approval", approval}, {"decision", decision}});
}

// ---- stacked previews (all under doc_mutex) --------------------------------

std::chrono::steady_clock::time_point Session::Impl::preview_now() const {
    return options.preview.now ? options.preview.now() : std::chrono::steady_clock::now();
}

// Drops the previews left unused for longer than the idle limit.
void Session::Impl::sweep_previews(std::chrono::steady_clock::time_point now) {
    preview_sweep.reset();
    for (auto it = previews.begin(); it != previews.end();) {
        if (now - it->second.used > options.preview.idle) {
            expired.push_back(it->first);
            while (expired.size() > 64) expired.pop_front();
            it = previews.erase(it);
            state_changed();
        } else {
            ++it;
        }
    }
}

// A read must report expiry even before the drain removes the entry.
Error Session::Impl::find_preview(const std::string& id, const std::string& where, PreviewEntry** out) {
    const auto it = previews.find(id);
    const auto now = preview_now();
    preview_sweep = now;
    if (it == previews.end() || now - it->second.used > options.preview.idle) {
        if (it != previews.end() || std::find(expired.begin(), expired.end(), id) != expired.end()) {
            const auto minutes = std::chrono::duration_cast<std::chrono::minutes>(options.preview.idle).count();
            return Error(caliper_codes::kPreviewExpired,
                         "The preview " + id + " was dropped after " + std::to_string(minutes) +
                             " minutes without use; preview.begin starts a new one.",
                         where);
        }
        return Error(caliper_codes::kPreviewNotFound,
                     "No preview has the id " + id + "; preview.begin starts one.", where);
    }
    it->second.used = now;
    *out = &it->second;
    return {};
}

// Publish the preview with its new base before a reader can take the new document.
// A conflict keeps the edits for discard or for an undo that restores the base.
void Session::Impl::refresh_previews() {
    for (auto& [id, entry] : previews) {
        if (doc && doc->id == entry.version->doc && doc->blueprint == entry.version->base) {
            entry.conflict = {};
            continue;
        }
        auto next = std::make_shared<Preview>(*entry.version);
        entry.conflict = refresh_preview(*next);
        if (!entry.conflict) entry.version = std::move(next);
    }
}

// Makes the preview's shadow the open blueprint with its stack applied again,
// when the open blueprint changed since the shadow was computed.
Error Session::Impl::refresh_preview(Preview& p) {
    if (!doc || doc->id != p.doc)
        return Error(caliper_codes::kHistoryConflict,
                     "The preview " + p.id +
                         " was made on a blueprint that is no longer open; discard it and begin a "
                         "new one on the open blueprint.");
    if (doc->blueprint == p.base) return {};
    blueprint::Blueprint s = doc->blueprint;
    for (const CommandInvocation& inv : p.stack) {
        json args = inv.args;
        BlueprintEdit e = edit_blueprint(s, inv.name, args);
        if (e.error)
            return Error(caliper_codes::kHistoryConflict,
                         "The open blueprint changed since the preview's edits were made, and its " + inv.name +
                             " no longer applies: " + e.error.message + " (" + e.error.code + ")",
                         e.error.where);
        s = std::move(e.blueprint);
    }
    p.base = doc->blueprint;
    p.shadow = std::move(s);
    state_changed();
    return {};
}

Error Session::Impl::use_preview(const std::string& id, const std::string& where, const Preview** out) {
    PreviewEntry* entry = nullptr;
    if (Error e = find_preview(id, where, &entry)) return e;
    if (entry->conflict) return entry->conflict;
    *out = entry->version.get();
    return {};
}

// The rule of a scoped preview: it takes new sources and panels, and
// changes only its target, the sources a target panel binds (following
// `from`) and the items it added itself.
Error Session::Impl::check_scope(const Preview& p, const std::string& name, const json& args) const {
    if (p.panel.empty() && p.source.empty()) return {};
    const std::string target = p.panel.empty() ? "source " + p.source : "panel " + p.panel;
    if (name == "blueprint.set_text" || name == "layout.set" || name == "layout.lock")
        return Error(caliper_codes::kPreviewOutOfScope,
                     "A preview of the " + target + " cannot replace the whole blueprint or the whole layout; change "
                                                    "the target with the other edits.",
                     "name");
    if (name == "source.add" || name == "panel.create") return {};
    std::set<std::string> panels;
    std::set<std::string> sources;
    if (!p.panel.empty()) panels.insert(p.panel);
    if (!p.source.empty()) sources.insert(p.source);
    for (const CommandInvocation& inv : p.stack) {
        if (inv.name == "panel.create") panels.insert(str_arg(inv.args, "id"));
        if (inv.name == "source.add") sources.insert(str_arg(inv.args, "id"));
    }
    if (const blueprint::Panel* panel = p.panel.empty() ? nullptr : p.shadow.find_panel(p.panel)) {
        std::vector<std::string> todo;
        for (const auto& slot : panel->bind)
            for (const std::string& b : slot.second.bindings) todo.push_back(b.substr(0, b.find('.')));
        while (!todo.empty() && sources.size() < 4096) {
            const std::string id = todo.back();
            todo.pop_back();
            if (!sources.insert(id).second) continue;
            const blueprint::Source* src = p.shadow.find_source(id);
            if (src && src->from) todo.push_back(*src->from);
        }
    }
    const bool panel_edit = name == "panel.patch" || name == "panel.remove" || name == "layout.place";
    const std::string id = str_arg(args, name == "layout.place" ? "panel" : "id");
    if (panel_edit ? panels.count(id) : sources.count(id)) return {};
    return Error(caliper_codes::kPreviewOutOfScope,
                 "This preview is about the " + target + ", so it changes only that target, the sources it "
                 "binds and what the preview added; " + id + " is outside it.",
                 name == "layout.place" ? "args.panel" : "args.id");
}

// An edit that names a preview: it applies to the shadow and reports no
// effect, so the registry neither journals it nor files a step.
CommandOutput Session::Impl::preview_edit(const CommandContext& ctx, bool dry) {
    auto quiet = [](CommandOutput out) {
        out.no_effect = true;
        return out;
    };
    if (!doc) return quiet(no_open_blueprint());
    const Preview* p = nullptr;
    if (Error e = use_preview(ctx.invocation.preview, "preview", &p)) return quiet(CommandOutput::fail(e));
    const std::string& name = ctx.invocation.name;
    const json& args = ctx.invocation.args;
    if (Error e = check_scope(*p, name, args)) return quiet(CommandOutput::fail(e));
    json completed = args;
    BlueprintEdit e = edit_blueprint(p->shadow, name, completed);
    if (e.error) return quiet(CommandOutput::fail(e.error));
    const std::string label = blueprint_label();
    json result = std::move(e.result);
    result[cmd::BlueprintEditResult::kWarnings] = warnings_json(e.warnings);
    result[cmd::BlueprintEditResult::kDiff] =
        unified_line_diff(blueprint::to_toml(p->shadow), blueprint::to_toml(e.blueprint), "a/" + label, "b/" + label);
    result[cmd::BlueprintEditResult::kApplied] = !dry;
    if (dry || e.blueprint == p->shadow) return CommandOutput::unchanged(std::move(result));
    CommandInvocation kept;
    kept.id = ctx.invocation.id;
    kept.name = name;
    kept.args = args;
    kept.args.erase("dry_run");
    kept.origin = ctx.invocation.origin;
    kept.merge_key = ctx.invocation.merge_key;
    const std::size_t bytes = kept.args.dump(-1, ' ', false, json::error_handler_t::replace).size() + name.size();
    // A run with one merge key sets the same thing each time, so its
    // newest edit takes the place of the one before.
    const bool merges = !kept.merge_key.empty() && !p->stack.empty() && p->stack.back().merge_key == kept.merge_key &&
                        p->stack.back().name == name;
    const std::size_t replaced = merges ? p->stack.back().args.dump(-1, ' ', false, json::error_handler_t::replace).size() +
                                              name.size()
                                        : 0;
    if (!merges && p->stack.size() >= options.preview.max_edits)
        return quiet(fail(caliper_codes::kPreviewTooManyEdits,
                          "The preview holds " + std::to_string(p->stack.size()) +
                              " edits, the most it takes; it can be committed or discarded, or a new one begun.",
                          "preview"));
    if (p->bytes - replaced + bytes > options.preview.max_bytes)
        return quiet(fail(caliper_codes::kPreviewTooLarge,
                          "The preview's edits would hold more than " +
                              std::to_string(options.preview.max_bytes >> 10) + " KiB of arguments.",
                          "preview"));
    auto next = std::make_shared<Preview>(*p);
    if (merges) {
        next->bytes -= replaced;
        next->stack.back() = std::move(kept);
    } else {
        next->stack.push_back(std::move(kept));
    }
    next->bytes += bytes;
    next->shadow = std::move(e.blueprint);
    previews.at(p->id).version = std::move(next);
    state_changed();
    return CommandOutput::unchanged(std::move(result));
}

json Session::Impl::scope_json(const std::string& id) { return id.empty() ? json(nullptr) : json(id); }

CommandOutput Session::Impl::preview_begin(const CommandContext& ctx) {
    std::lock_guard<std::mutex> lock(doc_mutex);
    if (!doc) return no_open_blueprint();
    sweep_previews(preview_now());
    const json& a = ctx.invocation.args;
    std::string id = str_arg(a, "id");
    const std::string panel = str_arg(a, "panel");
    const std::string source = str_arg(a, "source");
    if (!panel.empty() && !source.empty())
        return fail(caliper_codes::kPreviewBadScope, "A preview is about a panel or a source, not both.", "args.source");
    if (!panel.empty() && !doc->blueprint.find_panel(panel))
        return fail(caliper_codes::kPanelNotFound,
                    "The open blueprint has no panel " + panel + "; blueprint.get lists them.", "args.panel");
    if (!source.empty() && !doc->blueprint.find_source(source))
        return fail(caliper_codes::kSourceNotFound,
                    "The open blueprint has no source " + source + "; blueprint.get lists them.", "args.source");
    if (!id.empty() && previews.count(id))
        return fail(caliper_codes::kPreviewExists,
                    "A preview " + id + " is open already; preview.discard ends it.", "args.id");
    if (previews.size() >= options.preview.max_previews)
        return fail(caliper_codes::kPreviewTooMany,
                    std::to_string(previews.size()) +
                        " previews are open, the most a workspace keeps; commit or discard "
                        "one first.");
    while (id.empty() || previews.count(id)) id = "preview-" + std::to_string(next_preview++);
    expired.erase(std::remove(expired.begin(), expired.end(), id), expired.end());
    Preview p;
    p.id = id;
    p.doc = doc->id;
    p.base = doc->blueprint;
    p.shadow = doc->blueprint;
    p.panel = panel;
    p.source = source;
    previews.emplace(id, PreviewEntry{std::make_shared<const Preview>(std::move(p)), preview_now(), {}});
    state_changed();
    return CommandOutput::ok({{cmd::PreviewBeginResult::kId, id},
                              {cmd::PreviewBeginResult::kPanel, scope_json(panel)},
                              {cmd::PreviewBeginResult::kSource, scope_json(source)}});
}

CommandOutput Session::Impl::preview_diff(const CommandContext& ctx) {
    std::lock_guard<std::mutex> lock(doc_mutex);
    if (!doc) return no_open_blueprint();
    const Preview* p = nullptr;
    if (Error e = use_preview(str_arg(ctx.invocation.args, "id"), "args.id", &p)) return CommandOutput::fail(e);
    if (ctx.invocation.preview_in_window) window_preview = previews.at(p->id).version;
    const std::string label = blueprint_label();
    std::vector<blueprint::Diagnostic> diags = blueprint::validate(checks, p->shadow, resolver()).diagnostics;
    for (blueprint::Diagnostic& d : lint_blueprint_ui(checks, PieceLibrary::builtin(), workspace, p->shadow)) {
        if (d.code != caliper_codes::kPieceUiLintEmptyPanel && d.code != caliper_codes::kPieceUiLintBakedData &&
            d.code != caliper_codes::kPieceUiLintUnreadableText)
            diags.push_back(std::move(d));
    }
    return CommandOutput::ok(
        {{cmd::PreviewDiffResult::kId, p->id},
         {cmd::PreviewDiffResult::kEdits, p->stack.size()},
         {cmd::PreviewDiffResult::kDiff, unified_line_diff(blueprint::to_toml(doc->blueprint),
                                                           blueprint::to_toml(p->shadow), "a/" + label, "b/" + label)},
         {cmd::PreviewDiffResult::kWarnings, warnings_json(diags)},
         {cmd::PreviewDiffResult::kPanel, scope_json(p->panel)},
         {cmd::PreviewDiffResult::kSource, scope_json(p->source)}});
}

// Accept: the person's act, so only ui and builder commit. The edits run
// as the registry's follow-ups, after being applied again to the open
// blueprint here, so a stack that no longer applies changes nothing.
CommandOutput Session::Impl::preview_commit(const CommandContext& ctx) {
    if (!user_origin(ctx.invocation.origin))
        return fail(caliper_codes::kPreviewNotAllowed,
                    "Only the person commits a preview, with Accept in Caliper; it stays open for them to accept "
                    "or reject.");
    std::lock_guard<std::mutex> lock(doc_mutex);
    if (!doc) return no_open_blueprint();
    const Preview* p = nullptr;
    if (Error e = use_preview(str_arg(ctx.invocation.args, "id"), "args.id", &p)) return CommandOutput::fail(e);
    if (ctx.invocation.preview_in_window) window_preview = previews.at(p->id).version;
    const std::string label = blueprint_label();
    std::vector<blueprint::Diagnostic> diags = blueprint::validate(checks, p->shadow, resolver()).diagnostics;
    for (blueprint::Diagnostic& d : lint_blueprint_ui(checks, PieceLibrary::builtin(), workspace, p->shadow)) {
        if (d.code != caliper_codes::kPieceUiLintEmptyPanel && d.code != caliper_codes::kPieceUiLintBakedData &&
            d.code != caliper_codes::kPieceUiLintUnreadableText)
            diags.push_back(std::move(d));
    }
    json result{
        {cmd::PreviewCommitResult::kId, p->id},
        {cmd::PreviewCommitResult::kEdits, p->stack.size()},
        {cmd::PreviewCommitResult::kDiff, unified_line_diff(blueprint::to_toml(doc->blueprint),
                                                            blueprint::to_toml(p->shadow), "a/" + label, "b/" + label)},
        {cmd::PreviewCommitResult::kWarnings, warnings_json(diags)}};
    std::vector<CommandInvocation> edits = p->stack;
    const std::string group = p->id;
    previews.erase(group);
    state_changed();
    if (edits.empty()) return CommandOutput::unchanged(std::move(result));
    for (CommandInvocation& inv : edits) {
        inv.id.clear();
        inv.group = group;
        inv.merge_key.clear();
        inv.preview.clear();
    }
    CommandOutput out = CommandOutput::ok(std::move(result));
    out.follow_ups = std::move(edits);
    return out;
}

CommandOutput Session::Impl::preview_discard(const CommandContext& ctx) {
    std::lock_guard<std::mutex> lock(doc_mutex);
    PreviewEntry* entry = nullptr;
    if (Error e = find_preview(str_arg(ctx.invocation.args, "id"), "args.id", &entry)) return CommandOutput::fail(e);
    const Preview* p = entry->version.get();
    const std::string id = p->id;
    json result{{cmd::PreviewDiscardResult::kId, id}, {cmd::PreviewDiscardResult::kEdits, p->stack.size()}};
    previews.erase(id);
    state_changed();
    return CommandOutput::ok(std::move(result));
}

void Session::set_review(CommandOrigin origin, bool on) {
    impl_->queue->check_sequence();
    impl_->review_on[static_cast<std::size_t>(origin)].store(on);
}

ReviewSettings Session::review() const {
    ReviewSettings out;
    for (CommandOrigin o : {CommandOrigin::ui, CommandOrigin::builder, CommandOrigin::agent, CommandOrigin::mcp,
                            CommandOrigin::api})
        out.set(o, impl_->review_for(o));
    return out;
}

}  // namespace caliper_builder
