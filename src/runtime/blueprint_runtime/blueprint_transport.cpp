// The time transport in the blueprint runtime (blueprint_transport.h,
// design/instrument-interface.md, Transport Control, Run Pause and Cursor).
// The session has one cursor, which each window of the person shows. Thus a
// host that submits the person's commands (blueprint_live_host.h) gets each
// move as cursor.set or cursor.step, and the session moves its StepHistory
// and the value store in queue order: when two windows move the cursor at
// once, the later command sets it. A host that submits nothing, as a replay
// or the page of a viewer, moves its own cursor and copies it into its value
// store, so that references to the state `cursor` and the panels that read
// kept steps follow it. A hold never pauses the run.
#include "runtime/blueprint_runtime/blueprint_transport.h"
#include "core/events_gen.h"
#include "runtime/blueprint_runtime/component_kit.h"
#include "runtime/blueprint_runtime/control_props.h"
#include "runtime/ui/sternbild_theme.h"

#include <core/session/event.h>
#include <core/session/history.h>
#include <core/session/run_control.h>
#include <core/session/values.h>

#include "implot.h"

#include <cmath>
#include <string>
#include <utility>

namespace caliper_host {

namespace event_field = caliper_builder::event_field;

namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;

namespace {

// Records a move of the cursor by the person: the value store follows it,
// and a `cursor` event says how it changed (Cursor Events).
void moved(BlueprintLiveHost& host, const cb::CursorState& c, const char* change) {
    if (host.values) host.values->set_cursor(c);
    if (!host.events) return;
    cb::Event e;
    e.kind = cb::EventKind::cursor;
    e.origin = "ui";
    e.fields = {{event_field::kChange, change},
                {event_field::kStep, c.step},
                {event_field::kFirst, c.first},
                {event_field::kLatest, c.latest},
                {event_field::kPlaying, c.playing},
                {event_field::kSpeed, c.speed}};
    host.events->push(std::move(e));
}

// The person's move of the session's cursor, for the host to submit. The
// command states the cursor that the person wants, never a toggle, so that
// a second window that sends the same request gets the same cursor.
bool send(BlueprintLiveHost& host, const std::string& control, const char* name, nlohmann::json args) {
    cb::CommandInvocation inv;
    inv.origin = cb::CommandOrigin::ui;
    inv.source_panel = control;
    inv.name = name;
    inv.args = std::move(args);
    host.commands->push_back(std::move(inv));
    return true;
}

// The transport's actions, shared by the buttons and the keys of the
// transport `control`.
using Act = stock::TransportAction;

bool act(BlueprintLiveHost& host, Act a, const std::string& control) {
    // A viewer or a replay can move its local history. A published cursor changes only by command.
    const bool session = host.frame != nullptr;
    if (session ? !host.commands : !host.history) return false;
    const cb::CursorState now = host.window_cursor();
    const bool kept = session ? !host.frame->kept_steps.empty() : !host.history->kept_steps().empty();
    switch (a) {
        case Act::back:
        case Act::forward: {
            if (!kept) return false;
            const int count = a == Act::back ? -1 : 1;
            if (session) return send(host, control, "cursor.step", {{"count", count}});
            moved(host, host.history->step_cursor(count), "moved");
            return true;
        }
        case Act::play_hold: {
            cb::CursorState want = now;
            if (now.live || now.playing) {   // Hold: the view stays at its step
                want.live = false;
                want.playing = false;
                if (!kept) return false;
                if (session) return send(host, control, "cursor.set", {{"live", false}, {"playing", false}});
                moved(host, host.history->set_cursor(want), "held");
            } else {   // Play: toward the newest step
                want.playing = true;
                // The session plays only over kept steps (cursor.no_history).
                if (session) return kept && send(host, control, "cursor.set", {{"playing", true}});
                moved(host, host.history->set_cursor(want), "playing");
            }
            return true;
        }
        case Act::first: {
            if (!kept) return false;
            if (session) return send(host, control, "cursor.set", {{"step", now.first}, {"live", false}, {"playing", false}});
            cb::CursorState want = now;
            want.live = false;
            want.playing = false;
            want.step = now.first;
            moved(host, host.history->set_cursor(want), "moved");
            return true;
        }
        case Act::live: {
            if (now.live) return false;
            if (session) return send(host, control, "cursor.set", {{"live", true}});
            cb::CursorState want = now;
            want.live = true;
            moved(host, host.history->set_cursor(want), "live");
            return true;
        }
    }
    return false;
}

const blueprint::Control* transport_of(const blueprint::Blueprint& s) {
    for (const blueprint::Control& c : s.controls)
        if (c.kind == blueprint::ControlKind::transport) return &c;
    return nullptr;
}

}  // namespace

std::optional<stock::TransportAction> stock::transport_action(const caliper_ui::UiCommandCall& call) {
    if (call.name != "transport.act" || !call.args.is_object()) return std::nullopt;
    const auto op = call.args.value("op", std::string());
    if (op == "back") return TransportAction::back;
    if (op == "play_hold") return TransportAction::play_hold;
    if (op == "forward") return TransportAction::forward;
    if (op == "live") return TransportAction::live;
    return std::nullopt;
}

std::optional<double> stock::transport_speed(const caliper_ui::UiCommandCall& call) {
    if (call.name != "transport.speed") return std::nullopt;
    const auto it = call.args.find("speed");
    if (it == call.args.end() || !it->is_number()) return std::nullopt;
    const double speed = it->get<double>();
    if (!std::isfinite(speed) || speed <= 0.0) return std::nullopt;
    return speed;
}

nlohmann::json stock::transport_props(const blueprint::Control& control, bool show_title,
                                       const cb::CursorState& c, bool has_history, bool has_kept, bool run_paused) {
    nlohmann::json props = nlohmann::json::object();
    props["id"] = control.id;
    props["title"] = control.title.value_or(control.id);
    props["show_title"] = show_title;
    props["has_history_host"] = has_history;
    props["has_kept"] = has_kept;
    props["live"] = c.live;
    props["playing"] = c.playing;
    props["step"] = c.step;
    props["latest"] = c.latest;
    props["speed"] = std::isfinite(c.speed) ? c.speed : cb::CursorState{}.speed;
    props["run_paused"] = run_paused;
    return props;
}

bool draw_transport_control(const blueprint::Control& control, const ImRect& rect, const BlueprintLook& look,
                            BlueprintLiveHost& host, bool show_title) {
    if (rect.GetWidth() <= 1.0f || rect.GetHeight() <= 1.0f) return false;
    const LibraryUiComponent* comp = find_library_ui_component(control_component_name(blueprint::ControlKind::transport));
    if (!comp) return false;

    const ImVec2 cursor_pos = ImGui::GetCursorScreenPos();
    ImGui::PushID(control.id.c_str());
    const ImGuiID host_id = ImGui::GetID("##component_kit_host");
    caliper_ui::UiPanelHost* ui_host = acquire_component_host(host_id, *comp, "control:" + control.id);
    if (!ui_host) {
        ImGui::PopID();
        ImGui::SetCursorScreenPos(cursor_pos);
        return false;
    }

    const bool has_history = host.frame || host.history;
    const cb::CursorState c = host.window_cursor();
    const bool has_kept = host.frame ? !host.frame->kept_steps.empty() : host.history && !host.history->kept_steps().empty();
    const bool run_paused = host.run_state().state == "paused";

    caliper_ui::UiFrameInput input;
    input.panel_id = control.id;
    input.width = rect.GetWidth();
    input.height = rect.GetHeight();
    input.flush_padding = true;
    input.control_chrome = true;
    input.props = stock::transport_props(control, show_title, c, has_history, has_kept, run_paused);
    input.cursor.has_history = has_kept;
    input.cursor.step = c.step;
    input.cursor.first = c.first;
    input.cursor.latest = c.latest;
    input.cursor.live = c.live;
    input.cursor.playing = c.playing;
    input.cursor.speed = c.speed;

    const caliper_ui::UiPanelDrawOutput out = ui_host->draw(rect.Min, rect.Max, input, component_ui_look(look));
    record_component_draw_output(host_id, out);
    ImGui::PopID();
    ImGui::SetCursorScreenPos(cursor_pos);
    if (!out.error.ok() || (host.frame ? !host.commands : !host.history)) return false;

    bool changed = false;
    for (const caliper_ui::UiCommandCall& cmd : out.commands) {
        if (const auto action = stock::transport_action(cmd)) {
            changed = act(host, *action, control.id) || changed;
        } else if (const auto speed = stock::transport_speed(cmd)) {
            if (host.frame) {
                send(host, control.id, "cursor.set", {{"speed", *speed}});
                continue;
            }
            cb::CursorState want = host.history->cursor();
            want.speed = *speed;
            host.history->set_cursor(want);
            if (host.values) host.values->set_cursor(host.history->cursor());
        }
    }
    return changed;
}

bool handle_transport_keys(const blueprint::Blueprint& blueprint, BlueprintLiveHost& host) {
    const blueprint::Control* t = transport_of(blueprint);
    if (!t || !t->options.keys.value_or(true) || (!host.frame && !host.history)) return false;
    // A text field that holds the keyboard keeps its keys.
    if (ImGui::GetIO().WantTextInput) return false;
    bool changed = false;
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) changed = act(host, Act::play_hold, t->id) || changed;
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true)) changed = act(host, Act::back, t->id) || changed;
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true)) changed = act(host, Act::forward, t->id) || changed;
    if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) changed = act(host, Act::first, t->id) || changed;
    if (ImGui::IsKeyPressed(ImGuiKey_End, false)) changed = act(host, Act::live, t->id) || changed;
    return changed;
}

void draw_cursor_line(const blueprint::Panel& panel, const cb::CursorState& c) {
    if (panel.primitive != blueprint::Primitive::series || c.live) return;
    const double x = static_cast<double>(c.step);
    const ImPlotRect limits = ImPlot::GetPlotLimits();
    if (x < limits.X.Min || x > limits.X.Max) return;
    ImDrawList* dl = ImPlot::GetPlotDrawList();
    const ImVec2 top = ImPlot::PlotToPixels(x, limits.Y.Max);
    const ImVec2 bottom = ImPlot::PlotToPixels(x, limits.Y.Min);
    const ImU32 color = ImGui::GetColorU32(sternbild::col::bronze);
    ImPlot::PushPlotClipRect();
    dl->AddLine(ImVec2(std::round(top.x) + 0.5f, top.y), ImVec2(std::round(bottom.x) + 0.5f, bottom.y), color, 1.5f);
    const std::string label = std::to_string(c.step);
    dl->AddText(ImVec2(std::round(top.x) + 4.0f, top.y + 2.0f), color, label.c_str());
    ImPlot::PopPlotClipRect();
}

void tick_transport(BlueprintLiveHost& host, double seconds) {
    if (host.frame || !host.history) return;
    host.history->tick(seconds);
    if (host.values) host.values->set_cursor(host.history->cursor());
}

}  // namespace caliper_host
