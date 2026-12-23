// The controls of a blueprint (blueprint_live_host.h, design/instruments.md, Control
// Table, and design/instrument-interface.md, Controls).
//
// A control is one row: its title on the left, its widget on the right. This file
// draws these kinds:
//   slider     bound to param:<name>, it shows the script's parameter on the
//              parameter's own range and scale, narrowed by the options, and
//              submits a run command for each new value. A slider bound
//              to `value` or to a state holds the value in the
//              session's values.
//   button     bound to action:<name>, it queues the action; bound to
//              run:pause, it pauses a run that runs and resumes a paused one.
//   transport  bound to cursor, it controls the time cursor.
// A widget bound to the script is disabled, with the reason as its tooltip,
// when no script is attached, when the connection takes no control or when
// the script has no such parameter or action.
//
// RunControl supplies the current values and requests that await a reply. Each
// edit is a command in the outbox of the host: run.set_param, run.action and
// run.pause for a widget bound to the script, and control.set for one bound to
// `value` or to a state. While a slider moves, its commands carry
// `parameter_drag`: they preview the edit, and the release sends the committed
// value without it. The session records and publishes only the committed value.
//
// Without a session a control bound to `value` holds its value itself.
#include "runtime/blueprint_runtime/blueprint_live_host.h"
#include "runtime/blueprint_runtime/blueprint_transport.h"
#include "runtime/blueprint_runtime/component_kit.h"

#include <core/blueprint/state.h>
#include <core/commands/registry.h>

#include "protocol/caliper_codes.gen.h"
#include "core/names_gen.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <string>
#include <vector>

namespace caliper_host {

namespace {

namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;
using nlohmann::json;

// Adds the person's edit to the outbox. False when the control only shows a value.
bool submit(BlueprintLiveHost& host, const blueprint::Control& c, const std::string& command, json args,
            bool drag = false) {
    if (!host.commands) return false;
    cb::CommandInvocation inv;
    inv.origin = cb::CommandOrigin::ui;
    inv.source_panel = c.id;
    inv.parameter_drag = drag;
    // A run command names the script that the person saw, so that a new script never receives it.
    if (cb::is_run_control(command)) {
        if (!host.frame && !host.run) return false;
        inv.control_attachment = host.frame ? host.frame->run_attachment : host.run->control_session();
    }
    inv.name = command;
    inv.args = std::move(args);
    host.commands->push_back(std::move(inv));
    return true;
}

std::string key_of(const blueprint::Control& c) {
    return std::to_string(ImGui::GetID(c.id.c_str())) + "/" + c.id + "/" + c.bind;
}

void push_control_event(BlueprintLiveHost& host, const blueprint::Control& c, json value) {
    if (!host.events) return;
    cb::Event e;
    e.kind = cb::EventKind::control;
    e.panel = c.id;
    e.origin = "ui";
    e.fields = json{{"control", c.id}, {"bind", c.bind}, {"value", std::move(value)}};
    host.events->push(std::move(e));
}

// The bind string's target; a string that is not one reads as `value`, so
// the widget does not depend on the validator.
blueprint::ControlTarget target_of(const std::string& bind) {
    if (auto t = blueprint::parse_control_target(bind)) return *t;
    blueprint::ControlTarget t;
    t.kind = blueprint::ControlTarget::Kind::value;
    return t;
}

const cb::RunParam* find_param(const cb::RunState& st, const std::string& name) {
    for (const auto& p : st.params)
        if (p.name == name) return &p;
    return nullptr;
}

const cb::RunAction* find_action(const cb::RunState& st, const std::string& name) {
    for (const auto& a : st.actions)
        if (a.name == name) return &a;
    return nullptr;
}

// Why a widget bound to the script cannot act now, or "".
std::string why_disabled(const BlueprintLiveHost& host, const cb::RunState& st) {
    if ((!host.frame && !host.run) || !st.attached) return "No script is attached.";
    if (!st.control) return st.why_not.empty() ? "The stream takes no control." : st.why_not;
    if (st.state == "finished") return "The run finished. Start a new run.";
    return "";
}

// ---- values the blueprint holds (design/instrument-interface.md, Control Values) ----

// The values of controls without a session, by window and control.
std::map<std::string, json>& own_json() {
    static std::map<std::string, json> m;
    return m;
}
// The value that a moving slider sent last, by window and control. The release commits it: the
// value that the control reads can still be the one before, while the command waits for its turn.
std::map<std::string, double>& drag_values() {
    static std::map<std::string, double> m;
    return m;
}

// The state variable a control binds, from the blueprint shown.
const blueprint::StateVar* bound_state(const BlueprintLiveHost& host, const blueprint::Control& c) {
    const auto t = blueprint::parse_control_target(c.bind);
    if (!host.blueprint || !t || t->kind != blueprint::ControlTarget::Kind::state) return nullptr;
    for (const auto& s : host.blueprint->states)
        if (s.id == t->name) return &s;
    return nullptr;
}

// The value a reference reads now, or its default.
json read_reference(const BlueprintLiveHost& host, const blueprint::Reference& r) {
    if (host.frame) {
        const json v = cb::frame_value(*host.frame, r);
        return v.is_null() ? r.fallback : v;
    }
    if (r.kind == blueprint::Reference::Kind::state && r.target == blueprint::kCursorState && host.history) {
        const cb::CursorState cur = host.history->cursor();
        const std::string f = r.field.value_or("step");
        if (f == "first") return cur.first;
        if (f == "latest") return cur.latest;
        if (f == "step") return cur.step;
    }
    return host.values ? host.values->value(r) : r.fallback;
}

// The low or high bound of a slider or a range: a number, a reference's
// value, or the bound of its state.
std::optional<double> bound_of(const BlueprintLiveHost& host, const blueprint::Control& c, const char* key) {
    const auto ref = c.options.references.find(key);
    if (ref != c.options.references.end()) {
        const json v = read_reference(host, ref->second);
        if (v.is_number() && std::isfinite(v.get<double>())) return v.get<double>();
        return std::nullopt;
    }
    const std::optional<double>& literal = std::string_view(key) == "min" ? c.options.min : c.options.max;
    if (literal) return literal;
    if (const blueprint::StateVar* s = bound_state(host, c)) return std::string_view(key) == "min" ? s->min : s->max;
    return std::nullopt;
}

// The value a control starts with when nothing holds one.
json start_of(const BlueprintLiveHost& host, const blueprint::Control& c) {
    if (const blueprint::StateVar* s = bound_state(host, c)) return blueprint::state_initial_value(*s);
    const blueprint::ControlOptions& o = c.options;
    if (o.value) return *o.value;
    switch (c.kind) {
        case blueprint::ControlKind::slider: return bound_of(host, c, "min").value_or(0.0);
        case blueprint::ControlKind::button:
        case blueprint::ControlKind::transport: return nullptr;
    }
    return nullptr;
}

// The value a control bound to `value` or to a state shows now.
json current(const BlueprintLiveHost& host, const blueprint::Control& c) {
    if (host.frame) {
        const auto it = host.frame->controls.find(c.id);
        return it == host.frame->controls.end() ? start_of(host, c) : it->second;
    }
    if (host.values) {
        json v = host.values->control_value(c.id);
        if (!v.is_null()) return v;
    }
    const auto it = own_json().find(key_of(c));
    return it != own_json().end() ? it->second : start_of(host, c);
}

// Sends the value of a control bound to `value` or to a state: a preview while a drag goes on, and
// the committed value at the end of the edit. Returns whether anything took it.
bool write(BlueprintLiveHost& host, const blueprint::Control& c, const json& v, bool end) {
    if (host.frame || host.values) return submit(host, c, "control.set", {{"id", c.id}, {"value", v}}, !end);
    own_json()[key_of(c)] = v;
    if (end) push_control_event(host, c, v);
    return true;
}

bool draw_slider_component(const blueprint::Control& c, const blueprint::ControlTarget& t, const std::string& title,
                           const ImRect& rect, const BlueprintLook& look, BlueprintLiveHost& host) {
    const LibraryUiComponent* comp = find_library_ui_component(control_component_name(blueprint::ControlKind::slider));
    if (!comp) return false;

    double lo = c.options.min.value_or(0.0);
    double hi = c.options.max.value_or(1.0);
    bool log = c.options.log.value_or(false);
    double shown = 0.0;
    std::string why;
    const cb::RunParam* param = nullptr;
    cb::RunState st;
    if (t.kind == blueprint::ControlTarget::Kind::param) {
        st = host.run_state();
        why = why_disabled(host, st);
        param = why.empty() ? find_param(st, t.name) : nullptr;
        if (why.empty() && !param) why = "The script " + st.script + " has no parameter " + t.name + ".";
        if (param && param->type != "number" && param->type != "integer") {
            why = "The parameter " + t.name + " is not a number.";
            param = nullptr;
        }
        if (param) {
            if (!c.options.min && param->min) lo = *param->min;
            if (!c.options.max && param->max) hi = *param->max;
            if (!c.options.log) log = param->log;
            if (!c.options.min && !param->min) lo = std::min(0.0, param->value.is_number() ? param->value.get<double>() : 0.0);
            if (!c.options.max && !param->max)
                hi = std::max(lo + 1.0, param->value.is_number() ? 2.0 * std::fabs(param->value.get<double>()) : 1.0);
            const json& now = param->pending.is_number() ? param->pending : param->value;
            shown = now.is_number() ? now.get<double>() : lo;
        }
    } else {
        lo = bound_of(host, c, "min").value_or(0.0);
        hi = bound_of(host, c, "max").value_or(std::max(lo + 1.0, 1.0));
        const json now = current(host, c);
        shown = now.is_number() ? now.get<double>() : lo;
    }

    const blueprint::StateVar* state = bound_state(host, c);
    const bool integer = (param && param->type == "integer") || (state && state->type == blueprint::StateType::integer);
    const std::string bind_kind = t.kind == blueprint::ControlTarget::Kind::param   ? "param"
                                  : t.kind == blueprint::ControlTarget::Kind::state ? "state"
                                                                                    : "value";
    const std::string bind_name =
        (t.kind == blueprint::ControlTarget::Kind::param || t.kind == blueprint::ControlTarget::Kind::state) ? t.name : c.id;

    auto finite_or_null = [](double v) -> json { return std::isfinite(v) ? json(v) : json(nullptr); };
    json props = json::object();
    props["id"] = c.id;
    props["title"] = title;
    props["bind_kind"] = bind_kind;
    props["bind_name"] = bind_name;
    props["min"] = finite_or_null(lo);
    props["max"] = finite_or_null(hi);
    props["value"] = finite_or_null(shown);
    if (c.options.step && std::isfinite(*c.options.step)) props["step"] = *c.options.step;
    props["log"] = log;
    props["integer"] = integer;
    props["disabled"] = !why.empty();
    props["disabled_reason"] = why;

    const ImGuiID host_id = ImGui::GetID("##component_kit_host");
    caliper_ui::UiPanelHost* ui_host = acquire_component_host(host_id, *comp, "control:" + c.id);
    if (!ui_host) return false;

    caliper_ui::UiFrameInput input;
    input.panel_id = c.id;
    input.width = rect.GetWidth();
    input.height = rect.GetHeight();
    input.flush_padding = true;
    input.control_chrome = true;
    input.props = std::move(props);
    if (std::isfinite(shown)) {
        if (t.kind == blueprint::ControlTarget::Kind::param) input.params[t.name] = shown;
        else input.states[bind_name] = shown;
    }

    const caliper_ui::UiPanelDrawOutput out = ui_host->draw(rect.Min, rect.Max, input, component_ui_look(look));
    record_component_draw_output(host_id, out);
    if (!why.empty() || !out.error.ok()) return false;

    const std::string key = key_of(c);
    // The value to send for one edit: the release repeats the last preview unless it moved again.
    auto edited = [&](double v, bool moved, bool commit) {
        if (!commit) {
            drag_values()[key] = v;
            return v;
        }
        const auto last = drag_values().find(key);
        if (last == drag_values().end()) return v;
        const double sent = moved ? v : last->second;
        drag_values().erase(last);
        return sent;
    };

    auto to_sent = [integer](double v) -> json {
        return integer ? json(static_cast<std::int64_t>(std::llround(v))) : json(v);
    };

    if (param) {
        bool changed = false;
        for (const caliper_ui::UiCommandCall& cmd : out.commands) {
            if (cmd.name != "run.set_param" || !cmd.args.is_object()) continue;
            if (!cmd.args.contains("value") || !cmd.args["value"].is_number()) continue;
            const double v = cmd.args["value"].get<double>();
            if (!std::isfinite(v)) continue;
            // Keep the live preview during a drag. The release records its final value once.
            const bool commit = cmd.args.value("committed", false);
            const bool moved = cmd.args.value("changed", true);
            if (commit || moved)
                changed |= submit(host, c, cmd.name, {{"name", t.name}, {"value", to_sent(edited(v, moved, commit))}},
                                  !commit);
        }
        return changed;
    }

    std::optional<double> written_val;
    for (const caliper_ui::UiStateWrite& sw : out.state_writes) {
        if (sw.id == bind_name && sw.value.is_number()) {
            const double v = sw.value.get<double>();
            if (std::isfinite(v)) written_val = v;
        }
    }
    std::optional<double> committed_val;
    for (const caliper_ui::UiCommandCall& cmd : out.commands) {
        if (cmd.name != "control.commit" || !cmd.args.is_object()) continue;
        if (!cmd.args.contains("value") || !cmd.args["value"].is_number()) continue;
        const double v = cmd.args["value"].get<double>();
        if (std::isfinite(v)) committed_val = v;
    }
    if (committed_val) {
        write(host, c, to_sent(edited(*committed_val, written_val.has_value(), true)), true);
        return written_val.has_value();
    }
    if (written_val) return write(host, c, to_sent(edited(*written_val, true, false)), false);
    return false;
}

bool draw_button_component(const blueprint::Control& c, const blueprint::ControlTarget& t, const ImRect& rect,
                           const BlueprintLook& look, BlueprintLiveHost& host) {
    const LibraryUiComponent* comp = find_library_ui_component(control_component_name(blueprint::ControlKind::button));
    if (!comp) return false;

    const cb::RunState st = host.run_state();
    std::string why = blueprint_button_disabled_reason(t, st);
    const std::string label = blueprint_button_label(c, st);
    const bool pause = st.state != "paused" && st.state != "pausing";
    std::string bind_kind;
    std::string bind_name;
    if (t.kind == blueprint::ControlTarget::Kind::action) {
        bind_kind = "action";
        bind_name = t.name;
    } else if (t.kind == blueprint::ControlTarget::Kind::run_pause) {
        bind_kind = "run_pause";
        bind_name = pause ? "pause" : "resume";
    } else {
        why = "A button binds an action or run:pause.";
    }

    json props = json::object();
    props["id"] = c.id;
    props["label"] = label;
    props["bind_kind"] = bind_kind;
    props["bind_name"] = bind_name;
    props["script"] = st.script;
    props["disabled"] = !why.empty();
    props["disabled_reason"] = why;

    const ImGuiID host_id = ImGui::GetID("##component_kit_host");
    caliper_ui::UiPanelHost* ui_host = acquire_component_host(host_id, *comp, "control:" + c.id);
    if (!ui_host) return false;

    caliper_ui::UiFrameInput input;
    input.panel_id = c.id;
    input.width = rect.GetWidth();
    input.height = rect.GetHeight();
    input.flush_padding = true;
    input.control_chrome = true;
    input.props = std::move(props);

    const caliper_ui::UiPanelDrawOutput out = ui_host->draw(rect.Min, rect.Max, input, component_ui_look(look));
    record_component_draw_output(host_id, out);
    if (!why.empty() || !out.error.ok() || (!host.frame && !host.run)) return false;

    bool acted = false;
    for (const caliper_ui::UiCommandCall& cmd : out.commands) {
        if (cmd.name == "run.action" && t.kind == blueprint::ControlTarget::Kind::action) {
            acted |= submit(host, c, cmd.name, {{"name", t.name}});
        } else if (cmd.name == "run.pause" && t.kind == blueprint::ControlTarget::Kind::run_pause) {
            acted |= submit(host, c, cmd.name, {{"op", pause ? "pause" : "resume"}});
        }
    }
    return acted;
}

}  // namespace

std::string blueprint_run_control_disabled_reason(const BlueprintLiveHost& host, const caliper_builder::RunState& state) {
    return why_disabled(host, state);
}

std::string blueprint_button_disabled_reason(const blueprint::ControlTarget& t, const cb::RunState& st) {
    if (!st.attached) return "No script is attached.";
    if (!st.control) return st.why_not.empty() ? "The stream takes no control." : st.why_not;
    const bool action = t.kind == blueprint::ControlTarget::Kind::action;
    // A managed producer can still save the final checkpoint or release the finished run.
    if (st.state == "finished" && !(action && (t.name == "caliper.checkpoint" || t.name == "caliper.stop")))
        return "The run finished. Start a new run.";
    if (action) {
        const auto* a = find_action(st, t.name);
        if (!a) return "The script " + st.script + " has no action " + t.name + ".";
        if (a->running) return "The action runs now.";
        if (a->queued) return "The action waits for a checkpoint.";
    } else {
        if (st.stop_pending) return "Stop requested.";
        if (st.state == "none" || !st.step) return "The script has no checkpoint at which to pause.";
    }
    return {};
}

std::string blueprint_button_label(const caliper_builder::blueprint::Control& control, const caliper_builder::RunState& state) {
    const blueprint::ControlTarget t = target_of(control.bind);
    if (t.kind == blueprint::ControlTarget::Kind::run_pause) return state.state == "pausing" ? "Stop" : state.state != "paused" ? "Pause" : "Resume";
    std::string label = control.title.value_or(control.id);
    if (t.kind != blueprint::ControlTarget::Kind::action) return label;
    const cb::RunAction* a = state.attached ? find_action(state, t.name) : nullptr;
    if (a && (a->queued || a->running)) label += a->running ? "  \xC2\xB7 running" : "  \xC2\xB7 queued";   // ·
    return label;
}

float blueprint_control_height(const caliper_builder::blueprint::Control& control, const BlueprintLook& look) {
    (void)control;   // every kind takes one row
    return std::round(look.ui_size * look.text_scale * 2.0f);
}

bool draw_blueprint_control(const caliper_builder::blueprint::Control& control, const ImRect& rect, const BlueprintLook& look,
                       BlueprintLiveHost& host) {
    if (rect.GetWidth() <= 1.0f || rect.GetHeight() <= 1.0f) return false;
    if (control.kind == blueprint::ControlKind::transport)
        return draw_transport_control(control, rect, look, host, /*show_title=*/true);
    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    ImGui::PushID(control.id.c_str());
    bool changed = false;
    const std::string title = control.title.value_or(control.id);
    const blueprint::ControlTarget t = target_of(control.bind);
    if (control.kind == blueprint::ControlKind::slider) {
        changed = draw_slider_component(control, t, title, rect, look, host);
    } else if (control.kind == blueprint::ControlKind::button) {
        changed = draw_button_component(control, t, rect, look, host);
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(cursor);
    return changed;
}

cb::CommandResult apply_local_control(const cb::CommandInvocation& command, cb::ValueStore* values,
                                      cb::EventSink* events) {
    if (command.name != "control.set" || !values)
        return cb::CommandResult::failure(command.id, cb::Error(caliper_codes::kCommandNotAvailable,
            std::string("This view only reads: use ") + std::string(caliper_names::kProductAppTitle) +
                " to change this control.", ""));
    const std::string id = command.args.at("id").get<std::string>();
    if (cb::Error e = values->set_control(id, command.args.at("value"), command.origin, events, command.parameter_drag))
        return cb::CommandResult::failure(command.id, std::move(e));
    return cb::CommandResult::success(command.id, json{{"value", values->control_value(id)}});
}

void record_blueprint_pick(const std::string& panel, const caliper_builder::Event& pick, BlueprintLiveHost& host) {
    if (!host.values) return;
    // The pick's fields: the event's `fields` when the panel gave them, else
    // the keys of a live view's pick (entity, index, row_id, position).
    const json& f = pick.fields.contains("fields") && pick.fields["fields"].is_object() ? pick.fields["fields"] : pick.fields;
    cb::PickFields out;
    // A whole number of the pick, when it is a finite number of a magnitude
    // of at most 2^53 - 1, so that the rounding is exact and defined.
    auto integer = [&](const char* k) -> std::optional<std::int64_t> {
        const auto it = f.find(k);
        if (it == f.end() || !it->is_number()) return std::nullopt;
        const double d = it->get<double>();
        if (!std::isfinite(d) || std::fabs(d) > 9007199254740991.0) return std::nullopt;
        return static_cast<std::int64_t>(std::llround(d));
    };
    auto number = [&](const char* k) -> std::optional<double> {
        const auto it = f.find(k);
        return it != f.end() && it->is_number() ? std::optional<double>(it->get<double>()) : std::nullopt;
    };
    if (auto it = f.find("entity"); it != f.end() && it->is_string()) out.entity = it->get<std::string>();
    out.index = integer("index");
    out.row_id = integer("row_id");
    out.row = integer("row");
    out.column = integer("column");
    out.step = integer("step");
    out.value = number("value");
    if (auto x = number("x"), y = number("y"), z = number("z"); x && y && z) {
        out.position = std::array<double, 3>{*x, *y, *z};
    } else if (auto p = f.find("position"); p != f.end() && p->is_array() && p->size() == 3) {
        bool ok = true;
        for (const auto& v : *p) ok = ok && v.is_number();
        if (ok) out.position = std::array<double, 3>{(*p)[0].get<double>(), (*p)[1].get<double>(), (*p)[2].get<double>()};
    }
    if (auto a = pick.fields.find("annotation"); a != pick.fields.end() && a->is_string()) out.annotation = a->get<std::string>();
    // A program's pick (design/programmable-graphics.md, Picking): its id stands as the entity, so
    // that a select may name the program, and the item map's fields keep their names.
    if (auto pr = pick.fields.find("program"); pr != pick.fields.end() && pr->is_string()) {
        out.program = pr->get<std::string>();
        out.entity = *out.program;
        if (auto it = pick.fields.find("item"); it != pick.fields.end() && it->is_number_integer() &&
                                                 it->get<std::int64_t>() >= 0 && it->get<std::int64_t>() <= 0xffffffffll)
            out.item = static_cast<std::int64_t>(it->get<std::uint64_t>());
        if (auto st = pick.fields.find("step"); st != pick.fields.end() && st->is_number_integer())
            out.step = st->get<std::int64_t>();
        out.index.reset();
        if (auto ix = pick.fields.find("index"); ix != pick.fields.end() && ix->is_array() && ix->size() == 4) {
            std::array<std::int64_t, 4> t{-1, -1, -1, -1};
            for (std::size_t k = 0; k < 4; ++k)
                if ((*ix)[k].is_number_integer()) t[k] = (*ix)[k].get<std::int64_t>();
            out.tensor_index = t;
        }
        if (f.is_object())
            for (auto it = f.begin(); it != f.end() && out.program_fields.size() < 64; ++it)
                if (it.value().is_number() && std::isfinite(it.value().get<double>()))
                    out.program_fields.emplace_back(it.key(), it.value().get<double>());
    }
    // The pick event is in the ring already; the state write adds its own.
    host.values->record_pick(panel, out, cb::CommandOrigin::ui, host.events);
}

}  // namespace caliper_host
