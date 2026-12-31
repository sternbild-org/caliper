// approval_card.cpp: the words of an approval card (approval_card.h).
#include "approval_card.h"

#include <core/names_gen.h>
#include <core/session/runner_commands.h>
#include <core/session/session.h>

#include <nlohmann/json.hpp>

#include <algorithm>

namespace caliper_builder {

using nlohmann::json;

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

void populate_run_start_details(ApprovalCardText& c, const CommandInvocation& inv,
                                const RunInterpreter& interpreter) {
    c.body_lines.push_back(interpreter.path.empty() ? kNoRunInterpreterText
                                                  : "Python: " + run_card_field_text(interpreter.path));
    c.detail = c.body_lines.front();
    if (!interpreter.path.empty() && !interpreter.source.empty()) {
        const std::string source = "Source: " + run_card_field_text(interpreter.source);
        const std::string who_chose = run_interpreter_source_text(interpreter.source);
        c.body_lines.push_back(who_chose.empty() ? source : who_chose);
        c.detail += "\n" + source;
        if (!who_chose.empty()) c.detail += " (" + who_chose + ")";
    }
    c.body_lines.push_back(run_card_text(inv, ""));
    c.detail += "\n" + c.body_lines.back();
}

// The card of app.launch names the library file, which its approval is bound to.
void populate_launch_details(ApprovalCardText& c, const json& review) {
    const std::string library = str_arg(review, "library");
    c.body_lines.push_back("Native code: " + (library.empty() ? std::string("The app did not name the library file.")
                                                              : run_card_field_text(library)));
    c.body_lines.push_back("The library runs with your rights on this computer.");
    c.detail = c.body_lines.front() + "\n" + c.body_lines.back();
}

}  // namespace

std::string approval_who(const CommandInvocation& inv) {
    switch (inv.origin) {
        case CommandOrigin::mcp: return std::string(caliper_names::kProductMcpTitle);
        case CommandOrigin::agent:
            if (inv.client == "piece") return "UI piece";
            return inv.preview.empty() ? std::string("Side chat") : std::string(caliper_names::kProductAgentTitle);
        case CommandOrigin::api: return std::string(caliper_names::kProductHttpApiTitle);
        case CommandOrigin::builder: return "Builder";
        case CommandOrigin::ui:
            // The browser page of the browser session (Caliper API's session token).
            return inv.client == "browser" ? std::string(caliper_names::kProductWebTitle) : std::string("App");
        case CommandOrigin::viewer: return "Viewer";
    }
    return "Agent";
}

std::string approval_what(const CommandInvocation& inv, const OpenBlueprint* open) {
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
    } else if (n == "piece.save") {
        target = str_arg(a, "name");
    } else if (n == "piece.update") {
        const auto piece = a.find("piece");
        if (piece != a.end() && piece->is_object()) target = str_arg(*piece, "name");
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
        if (!script.empty()) target = run_card_field_text(script);
    } else if (n == "run.fork" || n == "run.stop") {
        target = str_arg(a, "run");
    } else if (n == "app.launch") {
        target = str_arg(a, "id");
    }
    return target.empty() ? n : n + " \xC2\xB7 " + target;   // ·
}

std::string approval_run_text(const CommandInvocation& inv, const std::string& script,
                              const RunInterpreter* interpreter) {
    const std::string& n = inv.name;
    const json& a = inv.args;
    // The model runner's commands (design/hosted-runs.md, Review Card).
    if (n == "run.start" || n == "run.fork" || n == "run.stop") return run_card_text(inv, script, interpreter);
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

std::string approval_loss(const CommandInvocation& inv, const OpenBlueprint* open) {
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

ApprovalCardText approval_card_text(const PendingApproval& p, const OpenBlueprint* open, const std::string& script) {
    const CommandInvocation& inv = p.invocation;
    ApprovalCardText c;
    c.who = approval_who(inv);
    c.what = approval_what(inv, open);
    c.loss = approval_loss(inv, open);
    if (inv.name == "run.start") {
        populate_run_start_details(c, inv, run_review_interpreter(p.review).value_or(RunInterpreter{}));
    } else if (inv.name == "app.launch") {
        populate_launch_details(c, p.review);
    } else if (inv.name.rfind("run.", 0) == 0 || inv.name == "intervene.set" || inv.name == "intervene.clear") {
        c.loss = approval_run_text(inv, script);
    }
    return c;
}

}  // namespace caliper_builder
