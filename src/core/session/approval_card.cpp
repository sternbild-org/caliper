// Build a card from the same command and document as its review.
#include "core/session/approval_card.h"

#include "core/names_gen.h"
#include <core/blueprint/format.h>
#include <core/commands/permissions.h>
#include <core/session/blueprint_edit.h>
#include <core/session/session.h>
#include <core/session/run_control.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <sstream>

namespace caliper_host {
namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;
using nlohmann::json;

// ---- the compact diff -------------------------------------------------------------------

namespace {

// A value as the card shows it: JSON, with whole numbers without a
// fraction and a space after each comma.
std::string show_value(const json& v) {
    if (v.is_number_float()) {
        const double d = v.get<double>();
        char buf[32];
        if (std::isfinite(d) && std::fabs(d) < 1e15 && d == std::floor(d)) std::snprintf(buf, sizeof buf, "%.0f", d);
        else std::snprintf(buf, sizeof buf, "%.6g", d);
        return buf;
    }
    if (v.is_array()) {
        std::string s = "[";
        for (size_t i = 0; i < v.size(); ++i) s += (i ? ", " : "") + show_value(v[i]);
        return s + "]";
    }
    if (v.is_object()) {
        std::string s = "{";
        bool first = true;
        for (auto it = v.begin(); it != v.end(); ++it) {
            s += (first ? "" : ", ") + json(it.key()).dump() + ": " + show_value(it.value());
            first = false;
        }
        return s + "}";
    }
    return v.dump();
}

std::string compact_value(const json& v, size_t max_value) {
    std::string s = show_value(v);
    if (s.size() > max_value && max_value > 3) {
        // Cut on a character boundary of UTF-8.
        size_t cut = max_value - 1;
        while (cut > 0 && ((unsigned char)s[cut] & 0xC0) == 0x80) --cut;
        s = s.substr(0, cut) + "\xE2\x80\xA6";   // …
    }
    return s;
}

// Flattens objects to dotted keys; arrays and scalars are leaves.
void flatten(const json& v, const std::string& prefix, std::map<std::string, json>* out) {
    if (v.is_object() && !v.empty()) {
        for (auto it = v.begin(); it != v.end(); ++it)
            flatten(it.value(), prefix.empty() ? it.key() : prefix + "." + it.key(), out);
    } else {
        (*out)[prefix] = v;
    }
}

void diff_objects(const json& before, const json& after, const std::string& label, bool strip_options, size_t max_value,
                  std::vector<WidgetDiffLine>* out) {
    std::map<std::string, json> a, b;
    flatten(before, "", &a);
    flatten(after, "", &b);
    std::set<std::string> keys;
    for (const auto& kv : a) keys.insert(kv.first);
    for (const auto& kv : b) keys.insert(kv.first);
    for (const std::string& k : keys) {
        auto ia = a.find(k), ib = b.find(k);
        if (ia != a.end() && ib != b.end() && ia->second == ib->second) continue;
        std::string key = k;
        if (strip_options && key.rfind("options.", 0) == 0) key = key.substr(8);
        if (!label.empty()) key = label + (key.empty() ? "" : "." + key);
        WidgetDiffLine line;
        line.key = key;
        if (ia == a.end()) {
            line.kind = WidgetDiffLine::Kind::added;
            line.after = compact_value(ib->second, max_value);
        } else if (ib == b.end()) {
            line.kind = WidgetDiffLine::Kind::removed;
            line.before = compact_value(ia->second, max_value);
        } else {
            line.before = compact_value(ia->second, max_value);
            line.after = compact_value(ib->second, max_value);
        }
        out->push_back(std::move(line));
    }
}

}  // namespace

std::vector<WidgetDiffLine> widget_compact_diff(const blueprint::Blueprint& before, const blueprint::Blueprint& after,
                                                const std::string& panel, size_t max_value) {
    std::vector<WidgetDiffLine> out;
    // The target panel first, its keys relative to it.
    const blueprint::Panel* pa = panel.empty() ? nullptr : before.find_panel(panel);
    const blueprint::Panel* pb = panel.empty() ? nullptr : after.find_panel(panel);
    if (pa && pb) {
        json ja = blueprint::to_json(*pa), jb = blueprint::to_json(*pb);
        ja.erase("id");
        jb.erase("id");
        diff_objects(ja, jb, "", true, max_value, &out);
    } else if (pa && !pb) {
        out.push_back({WidgetDiffLine::Kind::removed, "panel " + panel, panel, ""});
    }
    // The other panels and the sources: added, removed, or their changed keys.
    auto items = [&](const char* what, auto list_a, auto list_b) {
        std::map<std::string, json> a, b;
        for (const auto* x : list_a) a[x->id] = blueprint::to_json(*x);
        for (const auto* x : list_b) b[x->id] = blueprint::to_json(*x);
        for (const auto& kv : b)
            if (!a.count(kv.first)) out.push_back({WidgetDiffLine::Kind::added, std::string(what) + " " + kv.first, "", kv.first});
        for (const auto& kv : a) {
            auto it = b.find(kv.first);
            if (it == b.end()) {
                out.push_back({WidgetDiffLine::Kind::removed, std::string(what) + " " + kv.first, kv.first, ""});
            } else if (it->second != kv.second) {
                json x = kv.second, y = it->second;
                x.erase("id");
                y.erase("id");
                diff_objects(x, y, std::string(what) + " " + kv.first, false, max_value, &out);
            }
        }
    };
    std::vector<const blueprint::Panel*> panels_a, panels_b;
    for (const auto& p : before.panels)
        if (p.id != panel) panels_a.push_back(&p);
    for (const auto& p : after.panels)
        if (p.id != panel || !pa) panels_b.push_back(&p);
    if (!pa)
        for (auto it = panels_a.begin(); it != panels_a.end();) it = (*it)->id == panel ? panels_a.erase(it) : it + 1;
    items("panel", panels_a, panels_b);
    std::vector<const blueprint::Source*> sources_a, sources_b;
    for (const auto& s : before.sources) sources_a.push_back(&s);
    for (const auto& s : after.sources) sources_b.push_back(&s);
    items("source", sources_a, sources_b);
    const json la = before.layout ? blueprint::to_json(*before.layout) : json();
    const json lb = after.layout ? blueprint::to_json(*after.layout) : json();
    if (la != lb) out.push_back({WidgetDiffLine::Kind::changed, "layout", "", ""});
    return out;
}


std::vector<WidgetDiffLine> widget_item_lines(const json& item, size_t max_value) {
    std::map<std::string, json> keys;
    flatten(item, "", &keys);
    std::vector<WidgetDiffLine> out;
    for (const auto& kv : keys) {
        if (kv.first == "id" || kv.first.empty() || kv.second.is_null()) continue;
        if (kv.second.is_object() && kv.second.empty()) continue;
        WidgetDiffLine line;
        line.kind = WidgetDiffLine::Kind::added;
        line.key = kv.first;
        line.after = compact_value(kv.second, max_value);
        out.push_back(std::move(line));
    }
    // What the item is and its name first, then its keys in order.
    auto rank = [](const std::string& k) { return k == "primitive" ? 0 : k == "title" ? 1 : 2; };
    std::stable_sort(out.begin(), out.end(),
                     [&](const WidgetDiffLine& a, const WidgetDiffLine& b) { return rank(a.key) < rank(b.key); });
    return out;
}

namespace {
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

void populate_run_start_details(ApprovalCardContent& c, const cb::CommandInvocation& inv,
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

ApprovalCardContent approval_card_content(cb::Session& s, const cb::CommandInvocation& inv, const json& review) {
    ApprovalCardContent c;
    c.name = inv.name;
    c.origin = cb::command_origin_name(inv.origin);
    c.who = approval_who(inv);
    const std::optional<cb::OpenBlueprint> open = s.open_blueprint();
    const blueprint::Blueprint* before = open ? &open->blueprint : nullptr;
    c.what = approval_what(inv, open ? &*open : nullptr);
    c.loss = approval_loss(inv, open ? &*open : nullptr);
    if (inv.name == "run.start") {
        populate_run_start_details(c, inv, cb::run_review_interpreter(review).value_or(cb::RunInterpreter{}));
    } else if (inv.name.rfind("run.", 0) == 0 || inv.name == "intervene.set" || inv.name == "intervene.clear") {
        // The script of the run that the command names (a managed run), else
        // of the attached script.
        std::string script;
        const std::string target = str_arg(inv.args, "run");
        cb::ModelRunner* runner = s.model_runner();
        if (!target.empty() && target != cb::kUserRunId && runner) {
            for (const cb::RunEntry& e : runner->list())
                if (e.id == target) script = e.script;
        } else if (cb::RunControl* run = s.run_control()) {
            script = run->state().script;
        }
        c.loss = approval_run_text(inv, script);
    }
    c.rule = cb::permission_rule_key(inv);
    c.rules = s.approval_offers_rules(inv);
    const bool diff_review =
        review.is_object() && (review.contains("diff") || review.contains("warnings"));
    if (!diff_review) return c;
    c.review = true;
    c.loss.clear();
    if (const auto d = review.find("diff"); d != review.end() && d->is_string()) c.full_diff = d->get<std::string>();
    if (const auto w = review.find("warnings"); w != review.end() && w->is_array())
        for (const json& x : *w) {
            if (!x.is_object()) continue;
            const std::string code = str_arg(x, "code"), message = str_arg(x, "message");
            c.warnings.push_back(message.empty() ? code : code + ": " + message);
        }
    // The compact diff of the edit made on the open blueprint as it is now; the
    // review's unified diff when it no longer applies.
    if (before && cb::is_blueprint_edit_command(inv.name)) {
        const cb::BlueprintEdit e = cb::apply_blueprint_edit(*before, inv.name, inv.args, s.source_resolver());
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

}  // namespace caliper_host
