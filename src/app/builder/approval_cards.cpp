// approval_cards.cpp: the approval cards (approval_cards.h): the cards'
// logic over the session's pending approvals, and the app's tray that draws
// them with the shared strip (runtime/blueprint_runtime/approval_strip.h).
#include "runtime/interface_engine/luau_checks.h"
#include "app/builder/approval_cards.h"

#include <iostream>

#if CALIPER_WITH_BUILDER
#include "protocol/caliper_codes.gen.h"
#include "runtime/blueprint_runtime/diff_card.h"   // widget_compact_diff()
#include "core/names_gen.h"

#include <core/commands/permissions.h>
#include <core/commands/queue.h>
#include <core/commands/registry.h>
#include <core/session/run_control.h>
#include <core/session/session.h>
#include <core/session/events.h>
#include <chrono>
#include <core/session/blueprint_edit.h>
#include <core/blueprint/format.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include "app/shell/stderr_line.h"
#include <sstream>
#endif

namespace caliper_host {

#if CALIPER_WITH_BUILDER

namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;
using nlohmann::json;

namespace {
// A log line goes to the test's stream when there is one, and otherwise to standard error as one whole line.
void approval_line(std::ostream* err, const std::string& text) {
    if (err) *err << text << std::endl;
    else write_stderr_line(text);
}


std::string str_arg(const json& args, const char* key) {
    const auto it = args.find(key);
    return it != args.end() && it->is_string() ? it->get<std::string>() : std::string();
}

bool bool_arg(const json& args, const char* key, bool fallback) {
    const auto it = args.find(key);
    return it != args.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

int steps_arg(const json& args) {
    const auto it = args.find("steps");
    return it != args.end() && it->is_number_integer() ? std::max(1, it->get<int>()) : 1;
}

std::string steps_text(int n) { return std::to_string(n) + (n == 1 ? " step" : " steps"); }

// The last part of a path, as a file's name.
std::string file_name(const std::string& path) {
    const size_t cut = path.find_last_of("/\\");
    return cut == std::string::npos ? path : path.substr(cut + 1);
}

std::string panel_title(const blueprint::Blueprint* open, const std::string& id) {
    if (open)
        if (const blueprint::Panel* p = open->find_panel(id); p && p->title && !p->title->empty()) return *p->title;
    return id;
}

void populate_run_start_details(ApprovalCard& c, const cb::CommandInvocation& inv,
                                const cb::RunInterpreter& interpreter) {
    c.body_lines.push_back(interpreter.path.empty() ? cb::kNoRunInterpreterText
                                                  : "Python: " + cb::run_card_field_text(interpreter.path));
    c.detail = c.body_lines.front();
    if (!interpreter.path.empty() && !interpreter.source.empty()) {
        const std::string source = "Source: " + cb::run_card_field_text(interpreter.source);
        const std::string who_chose = cb::run_interpreter_source_text(interpreter.source);
        c.body_lines.push_back(who_chose.empty() ? source : who_chose);
        c.detail += "\n" + source;
        if (!who_chose.empty()) c.detail += " (" + who_chose + ")";
    }
    c.body_lines.push_back(cb::run_card_text(inv, ""));
    c.detail += "\n" + c.body_lines.back();
}

// The card of app.launch names the library file, which its approval is bound to.
void populate_launch_details(ApprovalCard& c, const json& review) {
    const std::string library = str_arg(review, "library");
    c.body_lines.push_back("Native code: " + (library.empty() ? std::string("The app did not name the library file.")
                                                              : cb::run_card_field_text(library)));
    c.body_lines.push_back("The library runs with your rights on this computer.");
    c.detail = c.body_lines.front() + "\n" + c.body_lines.back();
}

}  // namespace

// ---- one card -----------------------------------------------------------------------------

std::string approval_who(const cb::CommandInvocation& inv) {
    switch (inv.origin) {
        case cb::CommandOrigin::mcp: return std::string(caliper_names::kProductMcpTitle);
        case cb::CommandOrigin::agent:
            if (inv.client == "piece") return "UI piece";
            return inv.preview.empty() ? std::string("Side chat") : std::string(caliper_names::kProductAgentTitle);
        case cb::CommandOrigin::api: return std::string(caliper_names::kProductHttpApiTitle);
        case cb::CommandOrigin::builder: return "Builder";
        case cb::CommandOrigin::ui:
            // The browser page of the browser session (Caliper API's session token).
            return inv.client == "browser" ? std::string(caliper_names::kProductWebTitle) : std::string("App");
        case cb::CommandOrigin::viewer: return "Viewer";
    }
    return "Agent";
}

std::string approval_what(const cb::CommandInvocation& inv, const cb::OpenBlueprint* open) {
    const std::string& n = inv.name;
    const json& a = inv.args;
    const blueprint::Blueprint* bp = open ? &open->blueprint : nullptr;
    std::string target;
    if (n == "panel.patch" || n == "panel.remove") {
        target = panel_title(bp, str_arg(a, "id"));
    } else if (n == "panel.create") {
        target = str_arg(a, "title");
        if (target.empty()) target = str_arg(a, "id");
    } else if (n.rfind("source.", 0) == 0 || n.rfind("loader.", 0) == 0) {
        target = str_arg(a, "id");
    } else if (n == "layout.place") {
        target = panel_title(bp, str_arg(a, "panel"));
    } else if (n == "layout.set") {
        target = "layout";
    } else if (n == "blueprint.set_text") {
        if (open)
            target = open->blueprint.instrument.title && !open->blueprint.instrument.title->empty()
                         ? *open->blueprint.instrument.title
                         : open->id.value_or("Untitled");
    } else if (n == "instrument.save") {
        target = str_arg(a, "id");
        if (target.empty() && open) target = open->id.value_or("");
    } else if (n == "data.import") {
        const auto it = a.find("paths");
        if (it != a.end() && it->is_array() && !it->empty() && (*it)[0].is_string()) {
            target = file_name((*it)[0].get<std::string>());
            if (it->size() > 1) target += " +" + std::to_string(it->size() - 1);
        }
    } else if (n == "history.undo" || n == "history.redo") {
        target = steps_text(steps_arg(a));
    } else if (n == "run.set_param" || n == "run.action") {
        target = str_arg(a, "name");
    } else if (n == "intervene.set" || n == "intervene.clear") {
        const auto all = a.find("all");
        target = all != a.end() && all->is_boolean() && all->get<bool>() ? std::string("all") : str_arg(a, "point");
    } else if (n == "run.pause") {
        target = str_arg(a, "op");
    } else if (n == "run.start") {
        const std::string script = str_arg(a, "script");
        if (!script.empty()) target = cb::run_card_field_text(script);
    } else if (n == "run.fork" || n == "run.stop") {
        target = str_arg(a, "run");
    } else if (n == "app.launch") {
        target = str_arg(a, "id");
    }
    return target.empty() ? n : n + " \xC2\xB7 " + target;   // ·
}

std::string approval_run_text(const cb::CommandInvocation& inv, const std::string& script,
                              const cb::RunInterpreter* interpreter) {
    const std::string& n = inv.name;
    const json& a = inv.args;
    // The model runner's commands (design/hosted-runs.md, Review Card).
    if (n == "run.start" || n == "run.fork" || n == "run.stop") return cb::run_card_text(inv, script, interpreter);
    const std::string in = script.empty() ? std::string("the attached script") : script;
    if (n == "run.set_param") {
        const auto v = a.find("value");
        const std::string value = v == a.end() ? std::string("?") : v->is_string() ? v->get<std::string>() : v->dump();
        return "Set parameter " + str_arg(a, "name") + " to " + value + " in " + in +
               ". The change applies at the next step.";
    }
    if (n == "run.action") return "Run action " + str_arg(a, "name") + " in " + in + " at the next step.";
    // The interventions (design/gpu-programs.md, Intervention Effect).
    if (n == "intervene.set") {
        const std::string op = str_arg(a, "op");
        const std::string verb = op == "ablate" || op.empty() ? std::string("Ablate") : "Apply " + op + " to";
        return verb + " " + str_arg(a, "point") + " in " + in + " from the next step.";
    }
    if (n == "intervene.clear") {
        const auto all = a.find("all");
        if (all != a.end() && all->is_boolean() && all->get<bool>())
            return "Clear every intervention in " + in + " at the next step.";
        return "Clear the interventions on " + str_arg(a, "point") + " in " + in + " at the next step.";
    }
    if (n == "run.pause") {
        const std::string op = str_arg(a, "op");
        if (op == "resume") return "Resume " + in + ".";
        if (op == "step") {
            const auto c = a.find("count");
            const long long count = c != a.end() && c->is_number_integer() ? c->get<long long>() : 1;
            return "Run " + std::to_string(count) + (count == 1 ? " step" : " steps") + " of " + in + ", then pause.";
        }
        return "Pause " + in + " at the next step.";
    }
    return "";
}

std::string approval_loss(const cb::CommandInvocation& inv, const cb::OpenBlueprint* open) {
    const std::string& n = inv.name;
    const json& a = inv.args;
    std::string id = str_arg(a, "id");
    if (n == "instrument.save" && id.empty() && open) id = open->id.value_or("");
    if (n == "loader.update")
        return "Loader " + id + (bool_arg(a, "run", false) ? " overwritten and run" : " overwritten");
    if (n == "loader.run") return "Tables of loader " + id + " replaced";
    if (n == "loader.delete")
        return "Loader " + id + (bool_arg(a, "keep_outputs", false) ? " deleted" : " and its tables deleted");
    if (n == "loader.create") return "Python script run";   // it asks only for a Python loader with run set
    if (n == "instrument.save") return "Instrument " + (id.empty() ? std::string("of the open blueprint") : id) + " overwritten";
    if (n == "history.undo") return steps_text(steps_arg(a)) + " undone";
    if (n == "history.redo") return steps_text(steps_arg(a)) + " redone";
    return {};
}

std::vector<WidgetDiffLine> approval_diff_from_unified(const std::string& diff, size_t max_value) {
    // "key = value" lines of TOML; a header or a line of an array is kept whole.
    auto split = [&](const std::string& body, std::string* key, std::string* value) {
        const size_t eq = body.find(" = ");
        if (eq == std::string::npos || body.empty() || body[0] == '[') {
            *key = body;
            value->clear();
            return;
        }
        *key = body.substr(0, eq);
        *value = body.substr(eq + 3);
        if (value->size() > max_value && max_value > 3) *value = value->substr(0, max_value - 1) + "\xE2\x80\xA6";
    };
    std::vector<WidgetDiffLine> out;
    std::map<std::string, size_t> removed;   // key to its line in `out`, waiting for its added line
    size_t start = 0;
    int line_no = 0;
    while (start < diff.size()) {
        size_t end = diff.find('\n', start);
        if (end == std::string::npos) end = diff.size();
        const std::string l = diff.substr(start, end - start);
        start = end + 1;
        if (++line_no <= 2 || l.empty() || l.rfind("@@", 0) == 0) continue;
        if (l[0] != '-' && l[0] != '+') continue;
        std::string key, value;
        split(l.substr(1), &key, &value);
        if (key.empty()) continue;
        if (l[0] == '-') {
            removed[key] = out.size();
            out.push_back({WidgetDiffLine::Kind::removed, key, value.empty() ? key : value, ""});
            continue;
        }
        const auto it = removed.find(key);
        if (it != removed.end()) {
            WidgetDiffLine& r = out[it->second];
            r.kind = WidgetDiffLine::Kind::changed;
            r.after = value;
            removed.erase(it);
        } else {
            out.push_back({WidgetDiffLine::Kind::added, key, "", value.empty() ? key : value});
        }
    }
    return out;
}

// ---- the logic ----------------------------------------------------------------------------

ApprovalCards::ApprovalCards() = default;

ApprovalCards::ApprovalCards(Hooks hooks) : hooks_(std::move(hooks)) {}

void ApprovalCards::set_decisions(const std::string& path) {
    decisions_path_ = path;
    decisions_read_ = 0;
    decisions_waiting_.clear();
}

void ApprovalCards::clear() {
    cards_.clear();
    decisions_made_.clear();
    session_ = nullptr;
    owned_.reset();
    source_ = nullptr;
}

void ApprovalCards::line(const ApprovalCard& c, const std::string& detail) {
    if (hooks_.log) hooks_.log(c.origin + " approval", c.what, detail);
    std::ostringstream o;
    o << "[approval] " << c.id << " " << c.name << " (" << c.origin << ") " << detail;
    approval_line(hooks_.err, o.str());
}

void ApprovalCards::sync(cb::Session* s, bool busy, double now) {
    if (s != session_) {
        session_ = s;
        owned_ = s ? std::make_unique<SessionApprovals>(*s) : nullptr;
    }
    sync_source(owned_.get(), busy, now);
}

void ApprovalCards::sync_source(ApprovalSource* s, bool busy, double now) {
    if (s != source_) {
        cards_.clear();
        decisions_made_.clear();
        source_ = s;
    }
    if (!s) return;
    if (!busy && s->changed()) read_pending(*s, now);
    // A failed save leaves the approval open and produces no approval event.
    // The decision can be made again once its refusal arrives.
    for (auto& c : cards_) {
        if (busy || c.state != ApprovalState::deciding) continue;
        auto it = decisions_made_.find(c.id);
        if (it != decisions_made_.end() && it->second.wait_for(std::chrono::seconds::zero()) == std::future_status::ready) {
            const auto result = it->second.get();
            decisions_made_.erase(it);
            if (result.ok) continue;
            c.state = ApprovalState::waiting;
            // The card still waits for the person, thus it states why the click had no effect.
            const std::string why = result.error.code + ": " + result.error.message;
            if (std::find(c.warnings.begin(), c.warnings.end(), why) == c.warnings.end()) c.warnings.push_back(why);
        }
    }
    apply_decisions();
    cards_.erase(std::remove_if(cards_.begin(), cards_.end(),
                                [&](const ApprovalCard& c) {
                                    return c.state != ApprovalState::waiting && c.state != ApprovalState::deciding &&
                                           now - c.decided_at >= kKeepDecided;
                                }),
                 cards_.end());
}

void ApprovalCards::read_pending(ApprovalSource& s, double now) {
    const std::vector<cb::PendingApproval> pending = s.pending();
    std::set<std::string> ids;
    bool changed = false;
    for (const cb::PendingApproval& p : pending) {
        ids.insert(p.approval);
        if (find(p.approval)) continue;
        cards_.push_back(s.card(p));
        line(cards_.back(), "waiting");
        changed = true;
    }
    for (ApprovalCard& c : cards_) {
        if ((c.state == ApprovalState::waiting || c.state == ApprovalState::deciding) && !ids.count(c.id)) {
            settle(s, c, now);
            changed = true;
        }
    }
    // The waiting cards first, oldest first, then the decided ones.
    if (changed)
        std::stable_partition(cards_.begin(), cards_.end(), [](const ApprovalCard& c) {
            return c.state == ApprovalState::waiting || c.state == ApprovalState::deciding;
        });
}

ApprovalCard SessionApprovals::card(const cb::PendingApproval& p) {
    const auto frame = session_.frame_snapshot();
    const auto& review = frame->approvals->reviews.at(p.approval);
    const cb::CommandInvocation& inv = p.invocation;
    ApprovalCard c;
    c.id = p.approval;
    c.name = inv.name;
    c.origin = cb::command_origin_name(inv.origin);
    c.who = approval_who(inv);
    const auto& open = frame->editor.document;
    const blueprint::Blueprint* before = open ? &open->blueprint : nullptr;
    c.what = approval_what(inv, open.get());
    c.loss = approval_loss(inv, open.get());
    if (inv.name == "run.start") {
        populate_run_start_details(c, inv, cb::run_review_interpreter(p.review).value_or(cb::RunInterpreter{}));
    } else if (inv.name == "app.launch") {
        populate_launch_details(c, p.review);
    } else if (inv.name.rfind("run.", 0) == 0 || inv.name == "intervene.set" || inv.name == "intervene.clear") {
        c.loss = approval_run_text(inv, review.script);
    }
    c.invocation = inv;
    c.rule = cb::permission_rule_key(inv);
    c.rules = review.rules;
    const bool diff_review =
        p.review.is_object() && (p.review.contains("diff") || p.review.contains("warnings"));
    if (!diff_review) return c;
    c.review = true;
    c.loss.clear();
    if (const auto d = p.review.find("diff"); d != p.review.end() && d->is_string()) c.full_diff = d->get<std::string>();
    if (const auto w = p.review.find("warnings"); w != p.review.end() && w->is_array())
        for (const json& x : *w) {
            if (!x.is_object()) continue;
            const std::string code = str_arg(x, "code"), message = str_arg(x, "message");
            c.warnings.push_back(message.empty() ? code : code + ": " + message);
        }
    // The compact diff of the edit made on the open blueprint as it is now; the
    // review's unified diff when it no longer applies.
    if (before && cb::is_blueprint_edit_command(inv.name)) {
        const cb::BlueprintEdit e = cb::apply_blueprint_edit(caliper_ui::luau_checks(), *before, inv.name, inv.args, cb::FrameCatalog::resolver(frame->catalog));
        if (!e.error) {
            std::string target;
            if (inv.name == "panel.patch" || inv.name == "panel.remove") target = str_arg(inv.args, "id");
            if (inv.name == "panel.create") {
                // The new panel's keys, then whatever else changed.
                for (const blueprint::Panel& q : e.blueprint.panels)
                    if (!before->find_panel(q.id)) target = q.id;
                if (const blueprint::Panel* q = e.blueprint.find_panel(target)) c.diff = widget_item_lines(blueprint::to_json(*q));
                for (WidgetDiffLine& l : widget_compact_diff(*before, e.blueprint, std::string()))
                    if (l.key != "panel " + target) c.diff.push_back(std::move(l));
            } else {
                c.diff = widget_compact_diff(*before, e.blueprint, target);
            }
            for (const blueprint::Panel& q : before->panels) {
                const blueprint::Panel* after = e.blueprint.find_panel(q.id);
                if (!after || blueprint::to_json(*after) != blueprint::to_json(q)) c.panels.push_back(q.id);
            }
        }
    }
    if (c.diff.empty()) c.diff = approval_diff_from_unified(c.full_diff);
    return c;
}

std::vector<cb::PendingApproval> SessionApprovals::pending() { return approvals_->pending; }

bool SessionApprovals::changed() {
    const auto frame = session_.window_frame();
    if (!frame || approvals_ == frame->approvals->list) return false;
    approvals_ = frame->approvals->list;
    return true;
}

std::optional<cb::CommandResult> SessionApprovals::outcome(const std::string& id) {
    return approvals_->outcome(id);
}

std::future<cb::CommandResult> SessionApprovals::decide(const std::string& id, bool approve) {
    cb::CommandQueue& q = session_.queue();
    return approve ? q.approve(id) : q.deny(id);
}

std::future<cb::CommandResult> SessionApprovals::allow_always(
    const ApprovalCard& card, bool saved, std::function<void(const cb::Error&)> recorded) {
    return session_.submit_window_action(cb::Session::WindowAction::add_rule,
        [s = &session_, parked = card.invocation, saved, recorded = std::move(recorded)] {
            const auto error = s->allow_always(parked, saved ? cb::RuleScope::saved : cb::RuleScope::session);
            recorded(error);
            return error;
        }, card.id);
}

void ApprovalCards::settle(ApprovalSource& s, ApprovalCard& c, double now) {
    std::optional<cb::CommandResult> r;
    if (const auto it = decisions_made_.find(c.id); it != decisions_made_.end()) {
        if (it->second.valid() && it->second.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            r = it->second.get();
            if (r->error.code == caliper_codes::kCommandUnknownApproval) r.reset();
        }
        decisions_made_.erase(it);
    }
    if (!r) r = s.outcome(c.id);
    std::string detail;
    if (r && r->error.code == caliper_codes::kCommandNeedsApproval && !r->approval.empty() && r->approval != c.id) {
        // What the card showed changed while it waited, so the approval is
        // void and the command waits again on a new card, for the new
        // content, which the pending approvals already list: this card goes
        // at once, as no outcome.
        c.state = ApprovalState::withdrawn;
        c.decided_at = now - kKeepDecided;
        line(c, "reissued as " + r->approval);
        return;
    }
    if (!r) {
        c.state = ApprovalState::withdrawn;
        detail = "withdrawn";
    } else if (r->ok) {
        c.state = ApprovalState::approved;
        detail = "approved";
    } else if (r->error.code == caliper_codes::kCommandDenied) {
        c.state = ApprovalState::denied;
        detail = "denied";
    } else if (r->error.code == caliper_codes::kCommandCancelled || r->error.code == caliper_codes::kCommandShutdown) {
        c.state = ApprovalState::withdrawn;
        detail = "cancelled";
    } else {
        // Approved, and then the command failed, such as an edit whose change
        // is no longer the one shown.
        c.state = r->error.code == caliper_codes::kHistoryConflict ? ApprovalState::conflict : ApprovalState::failed;
        c.error = r->error.code;
        detail = r->error.code;
    }
    c.decided_at = now;
    line(c, detail);
}

bool ApprovalCards::decide(const std::string& id, bool approve) {
    if (!source_) return false;
    for (ApprovalCard& c : cards_) {
        if (c.id != id || c.state != ApprovalState::waiting) continue;
        decisions_made_[id] = source_->decide(id, approve);
        c.state = ApprovalState::deciding;
        return true;
    }
    return false;
}

bool ApprovalCards::decide_rule(const std::string& id, bool saved) {
    if (!source_) return false;
    for (ApprovalCard& c : cards_) {
        if (c.id != id || c.state != ApprovalState::waiting || !c.rules) continue;
        decisions_made_[id] = source_->allow_always(c, saved,
            [hooks = hooks_, id, name = c.name, origin = c.origin, saved](const cb::Error& error) {
                if (error) {
                    approval_line(hooks.err, "[approval] " + name + ": no rule added: " + error.code);
                    return;
                }
                const char* label = saved ? "rule saved" : "rule for this session";
                if (hooks.log) hooks.log(label, name, origin == "mcp" ? "mcp" : "side chat");
                approval_line(hooks.err, "[approval] " + id + " " + name + " (" + origin + ") " + label);
            });
        c.state = ApprovalState::deciding;
        return true;
    }
    return false;
}

bool ApprovalCards::allow_always(const std::string& id, bool saved) { return decide_rule(id, saved); }

bool ApprovalCards::approve(const std::string& id) { return decide(id, true); }

bool ApprovalCards::deny(const std::string& id) { return decide(id, false); }

void ApprovalCards::apply_decisions() {
    if (decisions_path_.empty()) return;
    if (waiting()) {
        std::error_code ec;
        const std::uintmax_t size = std::filesystem::file_size(decisions_path_, ec);
        if (!ec && size > decisions_read_) {
            std::ifstream in(decisions_path_, std::ios::binary);
            in.seekg((std::streamoff)decisions_read_);
            std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            // Whole lines only; a line still being written waits.
            const size_t last = text.rfind('\n');
            if (last != std::string::npos) {
                decisions_read_ += last + 1;
                size_t start = 0;
                while (start <= last) {
                    const size_t end = text.find('\n', start);
                    std::string l = text.substr(start, end - start);
                    start = end + 1;
                    while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
                    if (!l.empty() && l[0] != '#') decisions_waiting_.push_back(l);
                }
            }
        }
    }
    // Each decision goes to the oldest waiting card that matches; one that
    // finds none waits for a card.
    for (auto it = decisions_waiting_.begin(); it != decisions_waiting_.end();) {
        char verb[16] = "", name[72] = "", origin[16] = "";
        const int got = std::sscanf(it->c_str(), "%15s %71s %15s", verb, name, origin);
        const std::string v = verb;
        if (got < 2 || (v != "approve" && v != "deny" && v != "session" && v != "always")) {
            std::ostringstream o;
            o << "[approval] decision line ignored: " << *it;
            approval_line(hooks_.err, o.str());
            it = decisions_waiting_.erase(it);
            continue;
        }
        std::string id;
        bool rules = false;
        for (const ApprovalCard& c : cards_)
            if (c.state == ApprovalState::waiting && c.name == name && (got < 3 || c.origin == origin)) {
                id = c.id;
                rules = c.rules;
                break;
            }
        if (id.empty()) {
            ++it;
            continue;
        }
        it = decisions_waiting_.erase(it);
        if (v == "session" || v == "always") {
            if (!rules) {
                std::ostringstream o;
                o << "[approval] decision line ignored, the card offers no rule: " << v << " " << name;
                approval_line(hooks_.err, o.str());
                continue;
            }
            decide_rule(id, v == "always");
        } else {
            decide(id, v == "approve");
        }
    }
}

#endif  // CALIPER_WITH_BUILDER

// ---- the app's part -----------------------------------------------------------------------

#if CALIPER_WITH_BUILDER

struct ApprovalTray::Impl {
    Hooks hooks;
    ApprovalCards cards;
    ApprovalStrip strip{cards};
    bool started = false;
    bool closed = false;
};

ApprovalTray::ApprovalTray() : impl_(std::make_unique<Impl>()) {}

ApprovalTray::~ApprovalTray() = default;

void ApprovalTray::start(Hooks hooks) {
    Impl& im = *impl_;
    im.hooks = std::move(hooks);
    ApprovalCards::Hooks ch;
    ch.log = im.hooks.log;
    ch.err = im.hooks.err;
    im.cards = ApprovalCards(ch);
    im.cards.set_decisions(im.hooks.decisions);
    im.started = true;
}

void ApprovalTray::frame(caliper_builder::Session* session, bool busy, double now) {
    Impl& im = *impl_;
    if (!im.started || im.closed) return;
    im.cards.sync(session, busy, now);
    im.strip.frame(now);
}

void ApprovalTray::close() {
    impl_->closed = true;
    impl_->cards.clear();
}

void ApprovalTray::draw_strip() { impl_->strip.draw(); }

int ApprovalTray::shown_waiting() const { return impl_->strip.shown_waiting(); }

void ApprovalTray::point_to(const std::string& approval_id) { impl_->strip.point_to(approval_id); }

void ApprovalTray::mark_panel(const std::string& panel_id, const std::string& title, float x, float y, float w,
                              float h, float strip) {
    impl_->strip.mark_panel(panel_id, title, x, y, w, h, strip);
}

#else  // !CALIPER_WITH_BUILDER

// Without the builder there are no approvals to show.
struct ApprovalTray::Impl {};

ApprovalTray::ApprovalTray() : impl_(std::make_unique<Impl>()) {}
ApprovalTray::~ApprovalTray() = default;
void ApprovalTray::start(Hooks) {}
void ApprovalTray::frame(caliper_builder::Session*, bool, double) {}
void ApprovalTray::draw_strip() {}
void ApprovalTray::mark_panel(const std::string&, const std::string&, float, float, float, float, float) {}
void ApprovalTray::point_to(const std::string&) {}
void ApprovalTray::close() {}
int ApprovalTray::shown_waiting() const { return 0; }

#endif

}  // namespace caliper_host
