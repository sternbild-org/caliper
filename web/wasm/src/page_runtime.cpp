// page_runtime.cpp: the instrument page of Caliper Web (page_runtime.h). The app's BlueprintRuntime
// draws the instrument of this window from the mirror of the app's session (blueprint_mirror.h), which the
// snapshots of page.snapshot fill.
#include "page_runtime.h"
#include "web_input.h"
#include "web_interface_engine.h"

#include "compute/live/audio_gate.h"
#include "runtime/blueprint_runtime/blueprint_annotations.h"
#include "runtime/blueprint_runtime/blueprint_live_host.h"
#include "runtime/blueprint_runtime/blueprint_mirror.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/instrument_draw.h"
#include "runtime/blueprint_runtime/view_header_format.h"
#include "protocol/caliper_codes.gen.h"
#include "runtime/draw/draw_runtime_impl.h"   // the parameter bytes of the last encoded frame
#include "runtime/live/live_scene.h"
#include "runtime/live/live_views_scene.h"
#include "runtime/loading/loading_run.h"
#include "runtime/loading/workspace_loading.h"
#include "runtime/embed/embed_core.h"
#include "runtime/ui/run_heartbeat.h"
#include "runtime/ui/sternbild_theme.h"
#include "runtime/ui/window_bars.h"
#include "runtime/ui/work_area.h"
#include "runtime/interface_engine/ui_imgui.h"   // draw_ui_loading_state

#include <core/blueprint/layout.h>
#include <core/commands/command.h>
#include <core/session/page_snapshot.h>
#include <core/session/piece_library.h>
#include <core/session/program_host.h>   // ProgramStatus

#include <emscripten/emscripten.h>
#include <imgui.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace caliper_web {
namespace {

namespace bp = caliper_builder::blueprint;
namespace cb = caliper_builder;
using nlohmann::json;

constexpr char kInstrumentNotOpen[] = "Instrument not open in the app";
// The app's page says "Select Run" (source_gate_detail()). The run control is in the app and not in this page.
constexpr char kSelectRunInApp[] = "Select Run in Caliper App, and the views fill with live data.";

enum class Connection { connecting, connected, offline };

// Each piece names its own slots. Only the page player needs a page-wide name.
struct PageAudio {
    struct Clip {
        std::string name;
        std::string identity;
        std::optional<std::int64_t> step;
        json description;
    };
    std::map<std::string, std::map<std::string, Clip>> panels;
    caliper_ui::UiAudioInfo player;
    std::vector<std::pair<std::string, std::vector<caliper_ui::UiAudioAction>>> pending;

    void bind(const std::map<std::string, cb::PanelAudioSources>& sources) {
        panels.clear();
        for (const auto& [panel, slots] : sources) {
            for (const auto& [slot, source] : slots) {
                auto& clip = panels[panel][slot];
                clip.name = json::array({panel, slot}).dump();
                clip.step = source.step;
                clip.description = cb::panel_audio_source_json(source);
                clip.description["slot"] = clip.name;
                clip.identity = json::array({source.source, clip.description.at("step"), source.generation}).dump();
            }
        }
    }

    caliper_ui::UiAudioInfo read(const std::string& panel) const {
        caliper_ui::UiAudioInfo info;
        info.enabled = player.enabled;
        auto it = panels.find(panel);
        if (!info.enabled || it == panels.end()) return info;
        for (const auto& [slot, clip] : it->second) {
            const auto bound = player.clips.find(clip.name);
            if (bound == player.clips.end()) continue;
            auto& meta = info.clips[slot];
            meta = bound->second;
            meta.key = clip.identity;
            if (player.active_source == clip.name) {
                info.active_source = slot;
                info.playing = player.playing;
                info.position_s = player.position_s;
            }
        }
        return info;
    }

    std::optional<std::int64_t> submit(const std::string& panel, std::vector<caliper_ui::UiAudioAction> actions,
                                       std::int64_t displayed_step) {
        const auto it = panels.find(panel);
        if (!player.enabled || it == panels.end()) return std::nullopt;
        std::optional<std::int64_t> hold;
        std::string active = player.active_source;
        for (auto& action : actions) {
            auto clip = it->second.find(action.source);
            if (clip == it->second.end()) return std::nullopt;
            action.source = clip->second.name;
            if (action.kind == caliper_ui::UiAudioAction::Kind::play) {
                active = action.source;
                hold = clip->second.step.value_or(displayed_step);
            } else if (active != action.source) {
                return std::nullopt;
            }
        }
        pending.emplace_back(panel, std::move(actions));
        return hold;
    }
};

std::uint64_t g_page_serial = 0;

// What the person changed in the layout of one instrument in this window. The app and its file do not get it, and it
// stays until the blueprint changes or the page loads again.
struct LocalLayout {
    std::string blueprint;   // the version of the blueprint that it belongs to
    bool locked = false;
    std::set<std::string> closed;
};

struct Page {
    Page(CaliperCore* host, std::string id, bool person_window)
        : core(host), instrument(std::move(id)), person(person_window), serial(++g_page_serial) {}
    CaliperCore* const core;
    std::string instrument;   // the one that this window asks for; empty: a window of the person that has none yet
    const bool person;            // the person's own window: its host takes the run's commands
    const std::uint64_t serial;   // which page a command's answer belongs to
    caliper_host::BlueprintTextures textures;
    caliper_host::BlueprintMirror mirror;
    PageAudio audio;
    caliper_host::BlueprintRuntime runtime{textures, true};
    // The loading surfaces of the app's blueprint page, over the mirror's run: the run's status strip, the
    // cover of the whole instrument while it loads, and the stage that the cover reports.
    caliper_host::ProjectLoading load;
    bool waiting = false;         // the accepted mirror stays intact until the replacement arrives
    bool starting = false;
    bool drop_override = false;
    bool group_loading = false;
    bool covered = true;          // whether the draw being prepared covers the instrument
    bool terminal_cover = false;
    bool transition_cover = false;
    // The notices that the runtime shows now, from the last frame.
    std::map<std::string, cb::SnapshotNotice> notices;
    std::string answer = "connecting";   // the last answer's state: ok, or the refusal's code
    Connection connection = Connection::connecting;
    std::map<std::string, LocalLayout> layouts;   // by instrument
    LocalLayout* layout = &layouts[""];           // the one of the shown instrument
    caliper_alive::HeartbeatTracker heartbeat;
    caliper_ui::TabRow tab_row;
    std::string close_request;
    std::map<std::string, ImRect> close_buttons;
    // What the bars of the last draw have: the place of each control, and the text of each status item.
    caliper_ui::BarItems bar_items;
    std::vector<std::string> status_items;
    // Facts for Module.caliperStats.page.
    std::uint64_t snapshots = 0, frames_applied = 0, blueprints = 0, refused = 0;
    std::uint64_t completed = 0;   // the last command that the shown frame includes (FrameSnapshot::completed)
    std::uint64_t last_bytes = 0;
    double last_decode_ms = 0.0, last_apply_ms = 0.0;
    double draw_ms_sum = 0.0;
    std::uint64_t frames = 0;
    ImRect area;   // where the instrument drew in the last frame
};
std::unique_ptr<Page> g_page;
std::unique_ptr<Page> g_replacement;
// The project of the app, which only a window of the person gets. It stays while a page of another workspace loads.
std::shared_ptr<const cb::PageProject> g_project;
std::string g_project_version;
std::string g_window;   // the name of this window in page.snapshot, only for a window of the person
bool g_submitted_cover = true;
bool g_submitted_terminal = false;

Page& drawing_page() { return g_replacement ? *g_replacement : *g_page; }

// The commands that the page gave its host and whose answer has not come, by ticket: the control
// that sent each, so that its answer shows on that control of that page, as in the app's window.
struct SentCommand {
    std::uint64_t page = 0;
    std::string control, name;
    std::uint64_t generation = 0, window_command = 0;
};
std::map<int, SentCommand> g_sent;
int g_last_ticket = 0;

// Gives the person's control commands of the last draw to the page's host, in click order. The host
// sends them to the app, one at a time and in this order (web/src/blueprint/connection.ts).
void send_commands(Page& p) {
    const std::string& instrument = p.mirror.instrument();
    for (cb::CommandInvocation& inv : p.runtime.take_control_commands()) {
        // The app window can show another instrument, thus each command names the one of this window. A query with
        // request_id reads the reply of an earlier run.eval and takes no other argument.
        if (!instrument.empty() && cb::takes_instrument(inv.name) && !inv.args.contains("instrument") &&
            !inv.args.contains("request_id"))
            inv.args["instrument"] = instrument;
        // A ticket is free again once its answer came. INT_MAX commands are never open at once.
        g_last_ticket = g_last_ticket == std::numeric_limits<int>::max() ? 1 : g_last_ticket + 1;
        const int ticket = g_last_ticket;
        json context = {{"source_panel", inv.source_panel}, {"parameter_drag", inv.parameter_drag}, {"instrument", instrument}};
        if (inv.control_attachment) context["control_attachment"] = *inv.control_attachment;
        const std::string args = inv.args.dump(), sent_context = context.dump();
        g_sent[ticket] = {p.serial, inv.source_panel, inv.name, p.runtime.blueprint_generation(), inv.window_command};
        const int taken = EM_ASM_INT({
            var f = Module["onPageCommand"];
            if (!f) return 0;
            f($0, UTF8ToString($1), UTF8ToString($2), UTF8ToString($3));
            return 1;
        }, ticket, inv.name.c_str(), args.c_str(), sent_context.c_str());
        if (taken) continue;   // Without a host for commands the control sent nothing.
        g_sent.erase(ticket);
        p.runtime.note_command_answer(inv.source_panel, inv.window_command, nullptr);
    }
}

std::string string_field(const json& object, const char* key) {
    const auto field = object.find(key);
    return field != object.end() && field->is_string() ? field->get<std::string>() : std::string();
}

std::string page_title(const Page& p) {
    if (const auto& blueprint = p.mirror.blueprint(); blueprint && blueprint->instrument.title &&
        !blueprint->instrument.title->empty())
        return *blueprint->instrument.title;
    return p.mirror.instrument().empty() ? p.instrument : p.mirror.instrument();
}

std::size_t panel_count(const Page& p) {
    if (const auto& blueprint = p.mirror.blueprint())
        return std::count_if(blueprint->panels.begin(), blueprint->panels.end(),
                             [&](const bp::Panel& panel) { return !p.layout->closed.count(panel.id); });
    return 0;
}

// What the run bar shows, null while it has no readout.
json readout_info(const Page& p) {
    if (p.starting) return {{"state", "starting"}};
    const auto& readout = p.mirror.readout();
    if (!readout) return nullptr;
    json info = {{"state", readout->state}};
    if (readout->step) info["step"] = *readout->step;
    if (readout->accuracy) info["accuracy"] = readout->accuracy->value;
    if (readout->loss) info["loss"] = readout->loss->value;
    return info;
}

// The shown snapshot belongs to another cursor than the one of the page.
bool snapshot_pending(Page& p) { return p.mirror.panels().frame_held() || p.runtime.asked_cursor(); }

json page_info(Page& p) {
    const auto& blueprint = p.mirror.blueprint();
    json info{{"answer", p.answer}, {"hasBlueprint", blueprint.has_value()}, {"instrument", p.mirror.instrument()},
            {"title", page_title(p)}, {"displayed", p.mirror.displayed()}, {"layoutLocked", p.layout->locked},
            {"panelCount", panel_count(p)}, {"sourceCount", blueprint ? blueprint->sources.size() : 0},
            {"progress", p.mirror.displayed() ? p.mirror.run().progress_state() : json()},
            {"run", p.mirror.history().run()}, {"loadState", p.starting ? "starting" : p.mirror.load_state()},
            {"loadReason", p.starting ? "" : p.mirror.load_reason()}, {"readout", readout_info(p)},
            {"workspaceGeneration", p.mirror.workspace_generation()}, {"replacing", bool(g_replacement)},
            {"terminalCover", g_submitted_terminal}, {"unit", input_unit_size().x}};
    if (caliper_audio::enabled()) {
        const auto cur = p.runtime.asked_cursor().value_or(p.mirror.history().cursor());
        info["snapshotPending"] = snapshot_pending(p);
        info["audioStep"] = cur.live ? cur.latest : cur.step;
        info["audioRun"] = p.mirror.history().run();
        auto& sources = info["audioSources"] = json::object();
        if (p.mirror.displayed() && blueprint) {
            for (const auto& panel : blueprint->panels) {
                auto it = p.audio.panels.find(panel.id);
                if (it == p.audio.panels.end() || p.layout->closed.count(panel.id)) continue;
                for (const auto& entry : it->second) sources[entry.second.name] = entry.second.description;
            }
        }
    }
    return info;
}

// Keep the app layout tree intact. A local close only changes which leaves the browser draws.
std::optional<bp::LayoutNode> prune_closed(bp::LayoutNode node, const std::set<std::string>& closed) {
    using Kind = bp::LayoutNode::Kind;
    if (node.kind == Kind::panel) {
        if (closed.count(node.panel)) return std::nullopt;
        return node;
    }
    std::vector<bp::LayoutNode> children;
    for (auto& child : node.children)
        if (auto kept = prune_closed(std::move(child), closed)) children.push_back(std::move(*kept));
    if (children.empty()) return std::nullopt;
    if (node.kind == Kind::split) {
        if (children.size() == 1) return std::move(children.front());
        if (children.size() != 2) node.ratio.reset();
        if (children.size() != node.children.size()) node.shares.clear();
    }
    node.children = std::move(children);
    return node;
}

void show_open_panels(Page& p) {
    if (p.layout->closed.empty()) return p.runtime.clear_layout_override();
    auto root = cb::effective_layout(*p.mirror.blueprint());
    p.runtime.set_layout_override(root ? prune_closed(std::move(*root), p.layout->closed) : std::nullopt);
}

json close_error(const char* code, const std::string& message, const char* where) {
    return {{"ok", false}, {"error", {{"code", code}, {"message", message}, {"where", where}}}};
}

json close_leaf(Page& p, const std::string& id, bool control) {
    const auto& blueprint = p.mirror.blueprint();
    const auto* panel = !control && blueprint ? blueprint->find_panel(id) : nullptr;
    const auto* widget = control && blueprint ? blueprint->find_control(id) : nullptr;
    if ((!panel && !widget) || p.layout->closed.count(id))
        return close_error(control ? caliper_codes::kControlNotFound : caliper_codes::kPanelNotFound,
                           "The blueprint has no " + std::string(control ? "control " : "panel ") + id + ".", "args.id");
    if (p.layout->locked)
        return close_error(caliper_codes::kLayoutLocked,
                           "The instrument's layout is locked. Unlock Lock Layout first.", "instrument.layout_locked");
    if (!(panel ? panel->closable : widget->closable).value_or(true))
        return close_error(control ? caliper_codes::kControlNotClosable : caliper_codes::kPanelNotClosable,
                           "The " + std::string(control ? "control " : "panel ") + id + " is not closable.", "args.id");
    p.layout->closed.insert(id);
    show_open_panels(p);
    return {{"ok", true}};
}

void draw_close_button(Page& p, const caliper_host::BlueprintPanelFrame& frame) {
    const auto* panel = p.mirror.blueprint()->find_panel(frame.id);
    if (!panel || p.layout->locked || !panel->closable.value_or(true) ||
        (p.mirror.displayed() && p.runtime.page_covered())) return;
    // A narrow or headerless panel gives its only available button to Stop or Restart.
    if (const auto ui = p.runtime.ui_panel_output(frame.id);
        ui && (ui->running || ui->stopped) && !ui->browser_close_reserved) return;
    const auto look = caliper_host::house_blueprint_look();
    const bool strip = frame.header.GetHeight() >= 1.0f;
    const ImRect& bounds = strip ? frame.header : frame.rect;
    const float side = std::min({strip ? bounds.GetHeight() : std::round(22.0f * look.text_scale),
                                 bounds.GetWidth(), bounds.GetHeight()});
    if (side < 1.0f) return;
    const ImRect button(ImVec2(bounds.Max.x - side, bounds.Min.y), ImVec2(bounds.Max.x, bounds.Min.y + side));
    p.close_buttons.emplace(frame.id, button);

    ImGui::SetCursorScreenPos(button.Min);
    ImGui::PushID(frame.id.c_str());
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    bool clicked = false, hovered = false;
    if (ImGui::BeginChild("##remove-panel", button.GetSize(), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                              ImGuiWindowFlags_NoBackground)) {
        clicked = ImGui::InvisibleButton("##close", button.GetSize());
        hovered = ImGui::IsItemHovered();
        if (hovered) ImGui::SetTooltip("Remove panel");
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopID();

    const bool over_panel = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem |
                                                    ImGuiHoveredFlags_ChildWindows) &&
                            ImGui::IsMouseHoveringRect(frame.rect.Min, frame.rect.Max);
    if (over_panel || hovered) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(button.Min, button.Max, hovered ? look.plate_hover : look.plate);
        const ImVec2 c = button.GetCenter();
        const float arm = std::min(side * 0.25f, std::round(4.0f * look.text_scale));
        const ImU32 ink = hovered ? look.accent : look.secondary;
        const float thickness = std::max(1.0f, std::round(1.5f * look.text_scale));
        dl->AddLine(ImVec2(c.x - arm, c.y - arm), ImVec2(c.x + arm, c.y + arm), ink, thickness);
        dl->AddLine(ImVec2(c.x - arm, c.y + arm), ImVec2(c.x + arm, c.y - arm), ink, thickness);
    }
    if (clicked) p.close_request = frame.id;
}

// The runtime's notices follow the app's: a refusal shows as the panel's notice, and a notice that
// the app cleared is cleared with a success.
void sync_notices(Page& p, const std::map<std::string, cb::SnapshotNotice>& now) {
    const std::uint64_t gen = p.runtime.blueprint_generation();
    for (const auto& [panel, n] : now) {
        const auto it = p.notices.find(panel);
        if (it != p.notices.end() && it->second.command == n.command && it->second.error.code == n.error.code &&
            it->second.error.message == n.error.message && it->second.error.where == n.error.where)
            continue;
        p.runtime.note_command_result(panel, n.command, cb::CommandResult::failure("", n.error), gen);
    }
    for (const auto& [panel, n] : p.notices)
        if (!now.count(panel)) p.runtime.note_command_result(panel, n.command, cb::CommandResult::success("", json::object()), gen);
    p.notices = now;
}

// A place of the draw in CSS pixels, as the events of the browser and the regions of a picture of the page have it.
std::array<float, 4> css_rect(float x, float y, float w, float h) {
    const auto unit = input_unit_size();
    return {x * unit.x, y * unit.y, w * unit.x, h * unit.y};
}

json rect_json(float x, float y, float w, float h) {
    const auto rect = css_rect(x, y, w, h);
    return {{"x", rect[0]}, {"y", rect[1]}, {"w", rect[2]}, {"h", rect[3]}};
}

json rect_json(const ImRect& rect) {
    return rect_json(rect.Min.x, rect.Min.y, rect.GetWidth(), rect.GetHeight());
}

json pick_mask_stats(const caliper_host::BlueprintRuntime& runtime, std::string_view panel_id = {}) {
    json masks = json::object();
    for (const auto& [name, mask] : runtime.pick_mask_status(panel_id)) {
        masks[name] = {{"version", mask.version}, {"snapshotVersion", mask.snapshot_version}, {"count", mask.count},
                       {"convergenceFrames", mask.convergence_frames}, {"selectionVersion", mask.selection_version}};
    }
    return masks;
}

json ui_stats(const caliper_ui::UiPanelDrawOutput& out) {
    json widgets = json::array(), guard = json::object();
    for (const auto& w : out.widgets) widgets.push_back({{"kind", w.kind}, {"label", w.label},
                                                      {"rect", css_rect(w.rect[0], w.rect[1], w.rect[2], w.rect[3])}});
    for (const auto& [name, usage] : out.guard_usage)
        guard[name] = {{"used", usage.used}, {"limit", usage.limit}, {"ratio", usage.ratio}};
    const char* state = out.stopped ? "stopped" : out.running ? "held" : out.error_card ? "error" :
                        out.empty_state ? "empty" : out.loading ? "loading" : "ready";
    return {{"state", state}, {"frames", out.frames}, {"errorCard", out.error_card},
            {"loading", out.loading}, {"emptyState", out.empty_state},
            {"code", out.error.code}, {"message", out.error.message}, {"line", out.error.line}, {"column", out.error.column},
            {"running", out.running}, {"stopped", out.stopped}, {"published", out.published},
            {"heldMark", out.held_mark}, {"keptLastGoodFrame", out.kept_last_good_frame}, {"partialFrame", out.partial_frame},
            {"shownStep", out.shown_step ? json(*out.shown_step) : json()}, {"elapsedMs", out.elapsed_ms},
            {"memoryBytes", out.memory_bytes}, {"frameMs", out.frame_ms}, {"slowFrame", out.slow_frame},
            {"widgetsDrawn", out.widgets_drawn}, {"plotPointsDrawn", out.plot_points_drawn},
            {"canvasPrimitivesDrawn", out.canvas_primitives_drawn}, {"sceneViewsDrawn", out.scene_views_drawn},
            {"commandsQueued", out.commands_queued}, {"sourcesReady", out.source_gate.ready},
            {"sourcesBound", out.source_gate.total}, {"guardUsage", std::move(guard)}, {"widgets", std::move(widgets)}};
}

template <class T>
T read_scalar(const std::uint8_t* bytes) {
    T value;
    std::memcpy(&value, bytes, sizeof value);
    return value;
}

json drawn_params(const caliper_draw::DrawRuntime& draw) {
    const auto& runtime = draw.internals();
    const auto& params = runtime.piece.params;
    const auto& bytes = runtime.params_shown;
    json values = json::object();
    const std::size_t count = std::min(params.size(), bytes.size() / 4);
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint8_t* at = bytes.data() + 4 * i;
        const auto& param = params[i];
        switch (param.type) {
            case bp::ParamType::f32: values[param.name] = read_scalar<float>(at); break;
            case bp::ParamType::i32: values[param.name] = read_scalar<std::int32_t>(at); break;
            case bp::ParamType::u32: values[param.name] = read_scalar<std::uint32_t>(at); break;
        }
    }
    return values;
}

void add_drawn_programs(const caliper_live_views::SceneView& scene, std::map<std::string, json>& drawn_programs) {
    for (const auto* draw : scene.draw_runtimes())
        drawn_programs[draw->instance().program] = {{"frames", draw->status().frames}, {"params", drawn_params(*draw)}};
}

void add_scene_stats(Page& p, const std::string& id, json& item, std::map<std::string, json>& drawn_programs) {
    float rect[4];
    if (!p.runtime.scene_rect(id, rect)) return;
    item["sceneRect"] = rect_json(rect[0], rect[1], rect[2], rect[3]);
    bool down = false, pick_pending = false;
    if (p.runtime.scene_gesture(id, &down, &pick_pending))
        item["sceneGesture"] = {{"down", down}, {"pickPending", pick_pending}};
    json labels = json::array();
    for (const auto& label : p.runtime.scene_labels(id)) {
        const auto box = css_rect(label.x0, label.y0, label.x1, label.y1);   // two corners scale as a size does
        labels.push_back({{"text", label.text}, {"x0", box[0]}, {"y0", box[1]}, {"x1", box[2]}, {"y1", box[3]}});
    }
    item["labels"] = std::move(labels);
    if (const auto* scene = p.runtime.scene_view_of(id)) {
        const auto camera = scene->effective_camera();
        item["cameraMode"] = std::holds_alternative<caliper_scene::PanZoom>(camera) ? "panzoom" :
                             std::holds_alternative<caliper_scene::Orbit>(camera) ? "orbit" : "pinhole";
        item["camera"] = scene->drawn_camera_text();
        if (const auto* orbit = std::get_if<caliper_scene::Orbit>(&camera))
            item["sceneOrbit"] = {orbit->target[0], orbit->target[1], orbit->target[2],
                                  orbit->distance, orbit->azimuth, orbit->elevation};
        item["sceneGeneration"] = scene->generation();
        item["sceneFrames"] = scene->program_frames();
        add_drawn_programs(*scene, drawn_programs);
    }
}

json program_stats(const Page& p, const std::map<std::string, json>& drawn) {
    json programs = json::array();
    const auto& blueprint = p.mirror.blueprint();
    if (!blueprint) return programs;
    for (const cb::ProgramStatus& st : p.runtime.draw_program_status()) {
        const auto* program = blueprint->find_program(st.id);
        if (!program || !program->panel || p.layout->closed.count(*program->panel)) continue;
        json item = {{"id", st.id}, {"panel", *program->panel}, {"state", st.state}};
        if (const auto presented = drawn.find(st.id); presented != drawn.end()) item.update(presented->second);
        if (st.draw) {
            item["draw"] = {{"state", st.draw->state}, {"draws", st.draw->draws}, {"instances", st.draw->instances},
                            {"resource_step", st.draw->resource_step ? json(*st.draw->resource_step) : json()}};
            if (st.draw->error) {
                item["draw"]["error"] = st.draw->error->code + ": " + st.draw->error->message;
                item["code"] = st.draw->error->code;
            }
        }
        if (st.error) item["error"] = st.error->code + ": " + st.error->message;
        programs.push_back(std::move(item));
    }
    return programs;
}

std::unique_ptr<Page> make_page(CaliperCore* core, const std::string& instrument, bool person) {
    auto page = std::make_unique<Page>(core, instrument, person);
    Page& p = *page;
    p.runtime.set_isolated({}, false, &p.mirror.pieces());
    p.runtime.set_source(&p.mirror.panels());
    p.mirror.set_person_window(person);
    p.runtime.set_instruments(&p.mirror.events(), &p.mirror.run());
    p.runtime.set_instrument_state(&p.mirror.values(), &p.mirror.history());
    if (caliper_audio::enabled()) {
        p.runtime.set_browser_audio({
            [&p](const std::string& panel) { return p.audio.read(panel); },
            [&p](const std::string& panel, const auto& actions) {
                const auto cur = p.mirror.history().frame_cursor();
                return p.audio.submit(panel, actions, cur.live ? cur.latest : cur.step);
            }});
    }
    p.runtime.set_overlay([&p](const caliper_host::BlueprintPanelFrame& frame) { draw_close_button(p, frame); });
    // The scenes of scene panels draw on the module's WebGPU renderer, as its own scene views do.
    p.runtime.set_scene_layer([core](std::unique_ptr<caliper_gfx::Backend>* owned, caliper_gfx::Backend** gfx,
                                     const caliper_gfx::ProgramDesc** programs, std::string* why) {
        return caliper_live_views::open_layer(core, "scenes", owned, gfx, programs, why);
    });
    return page;
}

// The step in the title of a data panel, for an attached run as in the app window. The app window reads it from its
// freshness records. The page has no records, thus it reads the drawn data. The records also find each late source,
// and the frame gives the step and the arrival of its data. That age is right only for a panel that shows this step.
std::optional<caliper_alive::PanelHeaderFreshness> data_panel_step(std::string_view panel) {
    if (!g_page || !drawing_page().mirror.run().state().attached) return std::nullopt;
    const Page& p = drawing_page();
    const std::string id(panel);
    const auto step = p.runtime.data_step(id);
    if (!step) return std::nullopt;
    std::optional<std::int64_t> late_seconds;
    if (const auto& frame = p.mirror.frame_snapshot().page) {
        if (const auto late = frame->late.find(id); late != frame->late.end() && late->second.step == *step)
            late_seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() -
                                                                            late->second.arrived).count();
    }
    return caliper_alive::panel_step_title(*step, late_seconds);
}

// Shows another instrument in this window of the person. The present one stays below the cover until the app gives the
// new one. The host keeps the choice in the address and ends the request that waits for the present one.
void select_instrument(const std::string& id) {
    g_replacement.reset();
    g_page->instrument = id;
    g_page->waiting = g_page->covered = true;
    EM_ASM({
        var f = Module["onPageSelect"];
        if (f) f(UTF8ToString($0));
    }, id.c_str());
}

bool has_tab(const std::string& instrument) {
    return g_project && std::any_of(g_project->tabs.begin(), g_project->tabs.end(),
                                    [&](const cb::PageTab& tab) { return tab.id == instrument; });
}

// The instrument for a window of the person that has none: the one of the app window if it has a tab, then the first
// tab that opens. Empty when the project has none, or when the app did not give its project yet.
std::string first_instrument(const std::string& app_window) {
    if (!app_window.empty() && (!g_project || has_tab(app_window))) return app_window;
    return g_project ? cb::first_available(g_project->tabs) : std::string();
}

// The run item of the status bar. The app window reads the run from its connection with the script, and the page reads
// the run bar of the frame. The launch log opens only in the app window, thus the item takes no click here.
caliper_ui::StatusItem run_item(Page& p) {
    const auto& readout = p.mirror.readout();
    caliper_alive::HeartbeatInput in;
    in.attached = p.mirror.run().state().attached;
    if (p.starting) {
        in.run_state = "starting";
    } else if (readout) {
        in.run_state = readout->state;
        in.producer_alive = caliper::run_phase(in.attached, readout->state) == caliper::RunPhase::live;
        in.has_step = readout->step.has_value();
        in.step = readout->step.value_or(0);
        in.rate = readout->rate;
    }
    in.now_ns = static_cast<std::int64_t>(emscripten_get_now() * 1e6);
    const auto shown = p.heartbeat.update(in);
    caliper_ui::StatusItem item{caliper_ui::StatusFact::run, shown.summary_text, {}, "alive:status-heartbeat"};
    item.width = caliper_alive::status_heartbeat_width(shown);
    item.draw = [shown] { return caliper_alive::draw_status_heartbeat(shown); };
    return item;
}

// The bars of the app window, for the controls and the facts that this window has. Returns a pressed tab.
std::string draw_bars(Page& p) {
    using caliper_ui::StatusFact;
    auto& items = p.bar_items;
    items.clear();
    p.status_items.clear();
    const std::optional<bp::Blueprint>& blueprint = p.mirror.blueprint();
    // After a tab press the window still has the page of the instrument before, below the cover.
    const bool current = blueprint && (!p.person || p.mirror.instrument() == p.instrument);
    const bool ready = current && !p.waiting && !g_replacement;
    const caliper_ui::BarAction lock = caliper_ui::lock_layout_action(current && p.layout->locked, ready);
    caliper_ui::PageBarInput bar;
    if (!has_tab(p.instrument)) bar.title = page_title(p);
    bar.group = {caliper_ui::bar_action_width(lock), [&](float, bool) {
        if (caliper_ui::draw_bar_action(lock, items[lock.name])) p.layout->locked = !p.layout->locked;
    }};
    caliper_ui::draw_page_bar(bar, items);
    std::string pressed;
    if (page_runtime_has_tabs()) pressed = p.tab_row.draw({g_project->tabs, p.instrument}, items).open;

    std::vector<caliper_ui::StatusItem> status = {caliper_ui::renderer_item(p.core->renderer->name())};
    if (g_project && !g_project->allow_all.empty()) status.push_back(caliper_ui::allow_all_item(g_project->allow_all));
    switch (p.connection) {
        case Connection::connecting: status.push_back({StatusFact::connection, "connecting"}); break;
        case Connection::connected: status.push_back({StatusFact::connection, "connected"}); break;
        case Connection::offline:
            status.push_back({StatusFact::connection, "offline", {}, {}, sternbild::col::bronze});
            break;
    }
    status.push_back(run_item(p));
    caliper_ui::InstrumentFacts facts;
    if (g_project) facts.workspace = g_project->workspace;
    if (!p.person) facts.instrument = p.mirror.instrument();
    if (current) {
        const auto unsaved = [&](const cb::PageTab& tab) { return tab.id == p.mirror.instrument() && tab.unsaved; };
        facts.shown = {panel_count(p), blueprint->sources.size(), p.layout->locked,
                       g_project && std::any_of(g_project->tabs.begin(), g_project->tabs.end(), unsaved)};
    }
    caliper_ui::add_instrument_items(status, facts);
    sternbild::status_bar_begin();
    caliper_ui::draw_status_items(status, items);
    sternbild::status_bar_end();
    for (const auto& item : status) p.status_items.push_back(item.text);
    return pressed;
}

}  // namespace

void page_runtime_start(CaliperCore* core, const std::string& instrument, const std::string& window) {
    caliper_alive::set_panel_header_freshness_fn(&data_panel_step);
    g_submitted_cover = true;
    g_submitted_terminal = false;
    g_sent.clear();
    g_project.reset();
    g_project_version.clear();
    g_window = window;
    g_page = make_page(core, instrument, !window.empty());
}

void page_runtime_reply(int ticket, const std::string& envelope_json, std::uint64_t completed) {
    const auto it = g_sent.find(ticket);
    if (it == g_sent.end()) return;
    const SentCommand sent = std::move(it->second);
    g_sent.erase(it);
    Page* p = g_page && g_page->serial == sent.page                 ? g_page.get()
              : g_replacement && g_replacement->serial == sent.page ? g_replacement.get()
                                                                    : nullptr;
    if (!p) return;   // The page is gone.
    if (envelope_json.empty()) {
        p->runtime.note_command_answer(sent.control, sent.window_command, nullptr);
        return;
    }
    cb::CommandResultParse parsed = cb::command_result_from_json(json::parse(envelope_json, nullptr, false));
    cb::CommandResult result =
        parsed.error.ok() ? std::move(parsed.result) : cb::CommandResult::failure("", std::move(parsed.error));
    result.completed = completed;
    p->runtime.note_command_answer(sent.control, sent.window_command, &result);
    p->runtime.note_command_result(sent.control, sent.name, result, sent.generation, sent.window_command > 0);
}

bool page_runtime_active() { return g_page != nullptr; }

bool page_runtime_has_tabs() { return g_page && g_page->person && g_project && !g_project->tabs.empty(); }

bool page_runtime_feed_audio(const char* audio_json) {
    return g_page && caliper_audio::enabled() && parse_ui_audio(audio_json, &drawing_page().audio.player);
}

void page_runtime_stop() {
    g_replacement.reset();
    g_page.reset();
    g_sent.clear();
}

std::string page_runtime_request() {
    if (!g_page) return "{}";
    const Page& p = drawing_page();
    json args = json::object();
    if (!p.instrument.empty()) args["instrument"] = p.instrument;
    if (!p.waiting) {
        if (!p.mirror.blueprint_version().empty()) args["known_blueprint"] = p.mirror.blueprint_version();
        if (!p.mirror.frame_version().empty()) {
            args["known_frame"] = p.mirror.frame_version();
            if (p.person) {
                args["follow"] = true;
                args["known_completed"] = p.completed;
            }
        }
    }
    if (p.person) args["window"] = g_window;
    if (!g_project_version.empty()) args["known_tabs"] = g_project_version;
    if (!p.person && !p.drop_override) {
        if (const std::optional<std::int64_t> step = p.mirror.page_step()) args["cursor_step"] = *step;
        else if (p.mirror.page_live()) args["cursor_step"] = nullptr;
    }
    return args.dump();
}

bool page_runtime_apply(const std::string& envelope_json, std::string* why) {
    if (!g_page) {
        *why = "the page has not started";
        return false;
    }
    Page& accepted = *g_page;
    const double t0 = emscripten_get_now();
    accepted.answer = "invalid";
    const json env = json::parse(envelope_json, nullptr, false);
    if (!env.is_object() || !env.contains("ok") || !env["ok"].is_boolean()) {
        *why = "the answer is not a command envelope";
        return false;
    }
    ++accepted.snapshots;
    accepted.last_bytes = envelope_json.size();
    if (!env["ok"].get<bool>()) {
        const json err = env.value("error", json::object());
        accepted.answer = string_field(err, "code");
        if (accepted.answer.empty()) accepted.answer = "error";
        ++accepted.refused;
        if (accepted.person && accepted.answer == caliper_codes::kInstrumentNotFound) {
            // The project has the instrument no more, or it never had it. The next answer gives this window another one.
            g_replacement.reset();
            accepted.instrument.clear();
            accepted.waiting = accepted.covered = true;
            accepted.answer = "pending";
            return false;
        }
        *why = accepted.answer;
        return false;
    }
    cb::PageSnapshotDecode decoded = cb::page_snapshot_from_json(env.value("result", json::object()));
    const double t1 = emscripten_get_now();
    if (!decoded.ok()) {
        *why = decoded.why;
        return false;
    }
    const auto& snapshot = decoded.snapshot;
    if (snapshot.project) {
        g_project = snapshot.project;
        g_project_version = snapshot.tabs_version;
    }
    const auto* frame = snapshot.frame ? &*snapshot.frame : nullptr;
    if (accepted.person && accepted.instrument.empty()) {
        const std::string next = first_instrument(snapshot.instrument);
        if (!next.empty()) select_instrument(next);
        if (next.empty() || next != snapshot.instrument) {
            accepted.waiting = accepted.covered = true;
            const bool none = next.empty() && g_project;
            accepted.answer = !none ? "pending" : g_project->tabs.empty() ? "empty" : caliper_codes::kInstrumentNotFound;
            return false;
        }
    }
    const bool starting = snapshot.displayed && frame && frame->load_state == "starting";
    const bool restart_failed = frame && frame->load_state == "restart_failed";
    // No window shows the instrument any more, for example after the project opened again. The next request asks the app
    // to show it.
    const bool not_shown = accepted.person && !frame && snapshot.blueprint_version.empty() && snapshot.frame_version.empty();
    const bool old_run = !frame || (frame->run == accepted.mirror.history().run() &&
        (frame->workspace_generation.empty() || frame->workspace_generation == accepted.mirror.workspace_generation()));
    if (not_shown || (accepted.mirror.blueprint() && (starting ||
        (accepted.starting && old_run && !restart_failed && snapshot.displayed)))) {
        g_replacement.reset();
        accepted.waiting = true;
        accepted.starting |= starting;
        accepted.answer = "pending";
        return false;
    }
    if (g_replacement && frame && frame->workspace_generation != g_replacement->mirror.workspace_generation())
        g_replacement.reset();

    const bool was_open = drawing_page().mirror.displayed();
    const bool had_blueprint = accepted.mirror.blueprint().has_value();
    Page* target = &drawing_page();
    auto applied = target->mirror.apply(snapshot, target == &accepted);
    if (applied.stage_workspace) {
        if (!snapshot.blueprint_text) {
            // A fresh runtime needs the complete blueprint and its workspace pieces.
            applied.pending = true;
        } else {
            g_replacement = make_page(accepted.core, accepted.instrument, accepted.person);
            g_replacement->connection = accepted.connection;
            target = g_replacement.get();
            applied = target->mirror.apply(snapshot);
        }
    }
    Page& p = *target;
    if (!applied.why.empty()) {
        *why = applied.why;
        return false;
    }
    if (applied.pending) {
        p.waiting = true;
        p.drop_override |= applied.drop_override;
        accepted.answer = "pending";
        return false;
    }
    accepted.waiting = accepted.starting = accepted.drop_override = false;
    p.waiting = p.starting = p.drop_override = false;
    accepted.answer = p.answer = "ok";
    // Retire the old notices before replay, even when the next frame has the same refusal.
    if (applied.scope || applied.blueprint || applied.reload_pieces) sync_notices(p, {});
    if (applied.reload_pieces) p.runtime.clear_blueprint();
    if (applied.blueprint) {
        ++p.blueprints;
    }
    if (applied.scope || applied.blueprint) {
        p.transition_cover |= applied.scope && had_blueprint && !g_submitted_cover;
        p.load = caliper_host::ProjectLoading{};
        p.group_loading = had_blueprint;
        const auto& blueprint = p.mirror.blueprint();
        p.layout = &p.layouts[p.mirror.instrument()];
        if (p.layout->blueprint != p.mirror.blueprint_version())
            *p.layout = {{}, blueprint && blueprint->instrument.layout_locked.value_or(false), {}};
        show_open_panels(p);
    }
    p.layout->blueprint = p.mirror.blueprint_version();
    if (applied.blueprint || applied.reload_pieces) {
        const auto& blueprint = p.mirror.blueprint();
        if (blueprint) p.runtime.set_blueprint(*blueprint);
        else p.runtime.clear_blueprint();
    }
    if (applied.reload_pieces || (had_blueprint && applied.scope)) {
        p.load = caliper_host::ProjectLoading{};
        p.group_loading = true;
        p.runtime.reset_data_scope();
    }
    const auto& publication = p.mirror.frame_snapshot();
    p.runtime.set_frame_snapshot(publication.blueprint, publication.page, !p.person);
    p.completed = snapshot.completed;
    p.runtime.frame_includes(p.completed);
    if (applied.frame) ++p.frames_applied;
    if (applied.frame || applied.reload_pieces) sync_notices(p, p.mirror.notices());
    if (caliper_audio::enabled() && (applied.frame || was_open != p.mirror.displayed()))
        p.audio.bind(frame ? frame->audio_sources : std::map<std::string, cb::PanelAudioSources>{});
    p.last_decode_ms = t1 - t0;
    p.last_apply_ms = emscripten_get_now() - t1;
    return true;
}

void page_runtime_draw() {
    Page& p = drawing_page();
    const double t0 = emscripten_get_now();
    const std::optional<bp::Blueprint>& blueprint = p.mirror.blueprint();
    p.close_buttons.clear();
    p.covered = true;
    p.terminal_cover = false;
    const std::string pressed = draw_bars(p);

    // The instrument over the work area that the bars leave, as the app's blueprint page draws it.
    const ImRect area = caliper_host::work_area();
    p.area = area;
    ImGui::SetNextWindowPos(area.Min);
    ImGui::SetNextWindowSize(area.GetSize());
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, sternbild::col::ground);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                   ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoScrollWithMouse;
    if (ImGui::Begin("##caliper.page", nullptr, flags)) {
        if (p.waiting || p.transition_cover) {
            const auto stage = p.starting
                ? caliper::LoadStage{caliper::LoadStageId::python, "Waiting for the new run to connect"}
                : caliper::LoadStage{caliper::LoadStageId::frame, "Waiting for the first frame"};
            // The kept frame has the readout of the old run. The app shows the start in its run bar too.
            ImRect shown = area;
            if (p.starting && blueprint && caliper_host::ProjectLoading::live_sources(*blueprint)) {
                cb::RunReadout incoming;
                incoming.state = "starting";
                p.load.strip(shown, nullptr, &incoming);
            }
            p.load.cover(shown, p.load.report(stage, caliper_host::LoadFacts{}));
        } else if (blueprint && !p.mirror.displayed()) {
            // A saved instrument that the app does not have open: the banner of the page that this one
            // replaces, in the same words, over the panels' data as panel.data reads it. A panel without
            // data shows that page's state of such a panel, in its words, not a source's.
            caliper_host::LoadingRun loading_run(&p.mirror.run(),
                caliper_host::LoadSurface{kInstrumentNotOpen, "shows data when it is open in the app",
                                          0, 0, false, true});
            ImRect shown = area;
            const char* text = "The app does not have this instrument open. It shows data when the instrument is open in the app.";
            const float h = ImGui::GetFrameHeight();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(area.Min, ImVec2(area.Max.x, area.Min.y + h), sternbild::col::plate);
            dl->AddText(ImVec2(area.Min.x + sternbild::metric::pad, area.Min.y + (h - ImGui::GetFontSize()) * 0.5f),
                        sternbild::col::secondary, text);
            shown.Min.y = std::min(shown.Min.y + h, shown.Max.y);
            p.runtime.draw(shown, caliper_host::house_blueprint_look());
            p.covered = false;
        } else if (blueprint) {
            // The open instrument, with the loading surfaces of the app's blueprint page: the run bar
            // above the panels while the blueprint reads a live source, and one cover over the whole
            // instrument while it loads, from the mirror's run and the load facts of the snapshot.
            std::optional<caliper_host::LoadSurface> no_data;
            if (p.mirror.load_state() == caliper::kRunNotStarted) {
                caliper::SourceGate gate;
                gate.unavailable = true;
                no_data = {caliper::source_gate_title(gate, caliper::RunPhase::not_started), kSelectRunInApp, 0, 0, false, true};
            }
            caliper_host::LoadingRun loading_run(&p.mirror.run(), std::move(no_data), p.mirror.readout());
            std::optional<caliper_host::LoadSurface> status;
            caliper_host::InstrumentWindow window;
            if (caliper_host::ProjectLoading::live_sources(*blueprint)) {
                window.readout = caliper_host::LoadingRun::readout();
                status = p.load.run_status(caliper_host::ProjectLoading::shown_state(window.readout, p.mirror.load_state()),
                                           p.mirror.run().state().attached, p.mirror.load_reason());
            }
            if (status && p.load.run_failed()) loading_run.show_instead(*status);
            const auto draw = caliper_host::draw_instrument(p.runtime, p.load, area, caliper_host::house_blueprint_look(),
                                                           status, {true, p.mirror.load_shaders()}, p.group_loading, window);
            using Draw = caliper_host::InstrumentDraw;
            p.covered = draw != Draw::instrument;
            p.terminal_cover = draw == Draw::terminal_cover;
        } else {
            // Before the first snapshot: the loading state that the runtime's panels show.
            caliper_ui::draw_ui_loading_state(area.Min, area.Max, caliper::SourceGate{}, caliper_ui::sternbild_ui_look());
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
    if (p.person) {
        send_commands(p);
    } else {
        // A read-only page owns its control values.
        for (const auto& command : p.runtime.take_control_commands())
            p.runtime.note_command_result(command.source_panel, command.name,
                                          caliper_host::apply_local_control(command, &p.mirror.values(), &p.mirror.events()),
                                          p.runtime.blueprint_generation());
    }
    for (const auto& [panel, actions] : p.audio.pending) emit_ui_audio(panel, actions);
    p.audio.pending.clear();
    if (!p.close_request.empty()) {
        close_leaf(p, p.close_request, false);
        p.close_request.clear();
    }
    p.draw_ms_sum += emscripten_get_now() - t0;
    ++p.frames;
    if (!pressed.empty()) select_instrument(pressed);   // This can end the page that drew.
}

std::string page_runtime_stats() {
    if (!g_page) return "{}";
    Page& p = *g_page;
    json stats = page_info(p);
    json panels = json::object(), controls = json::object(), ui_pieces = json::object();
    json picks = json::object(), states = json::object();
    std::map<std::string, json> drawn_programs;
    const auto& links = p.runtime.last_draw_links();
    if (const auto& blueprint = p.mirror.blueprint()) {
        caliper_host::BlueprintLiveHost instruments{&p.mirror.events(), &p.mirror.run(), &p.mirror.values(),
                                                    &p.mirror.history(), &*blueprint};
        const cb::RunState run = instruments.run->state();
        for (const bp::Panel& panel : blueprint->panels) {
            if (p.layout->closed.count(panel.id)) continue;
            const auto* prepared = p.runtime.prepared(panel.id);
            json item = {{"notice", p.runtime.panel_notice(panel.id)},
                         {"phase", static_cast<int>(p.runtime.panel_phase(panel.id))}, {"prepared", prepared != nullptr},
                         {"title", prepared ? prepared->title : caliper_host::blueprint_panel_title(*blueprint, panel)},
                         {"primitive", bp::to_string(panel.primitive)}, {"closable", !p.layout->locked && panel.closable.value_or(true)},
                         {"state", prepared && !prepared->state.ready() ? json(prepared->state.label) : json()},
                         {"info", prepared ? prepared->info : ""}};
            if (prepared && panel.primitive == bp::Primitive::series) {
                json lines = json::array();
                for (const auto& line : prepared->series.lines) lines.push_back(line.name);
                item["lines"] = std::move(lines);
            }
            if (prepared && panel.primitive == bp::Primitive::text) {
                item["text"] = prepared->text.text;
                item["value"] = prepared->text.value;
                if (prepared->text.bound && panel.options.bound_text) {
                    std::map<std::string, json> extra;
                    if (panel.bind.count("value")) extra["value"] = prepared->text.value_json;
                    item["text"] = caliper_host::blueprint_bound_text_string(*panel.options.bound_text, instruments, extra);
                }
            }
            if (const auto rect = links.panel_rects.find(panel.id); rect != links.panel_rects.end())
                item["rect"] = rect_json(rect->second);
            if (const auto rect = links.panel_content_rects.find(panel.id); rect != links.panel_content_rects.end())
                item["contentRect"] = rect_json(rect->second);
            if (const auto rect = p.close_buttons.find(panel.id); rect != p.close_buttons.end() && !p.layout->locked)
                item["closeButton"] = rect_json(rect->second);
            if (const auto pick = p.mirror.values().last_pick(panel.id)) picks[panel.id] = cb::pick_snapshot_json(*pick);
            if (item.contains("contentRect")) {
                const bool scene = panel.primitive == bp::Primitive::scene;
                if (scene) add_scene_stats(p, panel.id, item, drawn_programs);
                const bool offline = prepared && prepared->state.kind == caliper_host::PanelStateKind::offline;
                if (!p.mirror.displayed() && (offline || (scene && !item.contains("sceneRect"))))
                    item["state"] = kInstrumentNotOpen;
            }
            if (panel.primitive == bp::Primitive::ui) {
                if (const auto out = p.runtime.ui_panel_output(panel.id)) {
                    json ui = ui_stats(*out);
                    ui["pickMasks"] = pick_mask_stats(p.runtime, panel.id);
                    ui_pieces[panel.id] = std::move(ui);
                    if (item.contains("contentRect")) {
                        for (const auto& widget : out->widgets) {
                            if (widget.kind != "scene") continue;
                            if (const auto* scene = p.runtime.ui_viewport_scene(panel.id, widget.label))
                                add_drawn_programs(*scene, drawn_programs);
                        }
                    }
                }
            }
            panels[panel.id] = std::move(item);
        }
        const auto refusals = p.runtime.command_refusals();
        for (const bp::Control& control : blueprint->controls) {
            if (p.layout->closed.count(control.id)) continue;
            if (const auto rect = links.control_rects.find(control.id); rect != links.control_rects.end()) {
                json item = {{"title", control.title.value_or(control.id)}, {"kind", bp::control_kind_name(control.kind)},
                             {"value", p.mirror.values().control_value(control.id)},
                             {"closable", !p.layout->locked && control.closable.value_or(true)}, {"rect", rect_json(rect->second)}};
                if (control.kind == bp::ControlKind::button) {
                    const auto why = caliper_host::blueprint_run_control_disabled_reason(instruments, run);
                    item["text"] = caliper_host::blueprint_button_label(control, run);
                    item["enabled"] = why.empty();
                    item["why"] = why;
                }
                // The refusal of the control's last command, as the app window keeps it.
                if (const auto refusal = refusals.find(control.id); refusal != refusals.end())
                    item["refusal"] = {{"command", refusal->second.first}, {"code", refusal->second.second.code},
                                       {"message", refusal->second.second.message}};
                controls[control.id] = std::move(item);
            }
        }
        for (const bp::StateVar& sv : blueprint->states) {
            bp::Reference ref;
            ref.kind = bp::Reference::Kind::state;
            ref.target = sv.id;
            states[sv.id] = p.mirror.values().value(ref);
        }
    }
    // The layout of the last draw, relative to the instrument's area, as the app's tools report theirs.
    json layout = json::array(), tabs = json::array();
    for (const auto& l : p.runtime.layout().panels)
        layout.push_back({{"id", l.id}, {"control", l.control}, {"tab", l.tab},
                          {"rect", rect_json(l.rect.x - p.area.Min.x, l.rect.y - p.area.Min.y, l.rect.w, l.rect.h)}});
    for (const auto& t : p.runtime.layout().tabs)
        tabs.push_back({{"path", t.path}, {"active", t.active}, {"labels", t.labels},
                        {"bar", rect_json(t.bar.x, t.bar.y, t.bar.w, t.bar.h)}});

    json bars = json::object();
    for (const auto& [name, rect] : p.bar_items) bars[name] = rect_json(rect);
    json cursor = cb::cursor_json(p.mirror.history().cursor());
    cursor["keptSteps"] = p.mirror.history().kept_steps();
    stats.update({{"states", std::move(states)}, {"picks", std::move(picks)}, {"pickMasks", pick_mask_stats(p.runtime)},
                  {"cursor", std::move(cursor)}, {"programs", program_stats(p, drawn_programs)},
                  {"layout", std::move(layout)}, {"tabs", std::move(tabs)},
                  {"blueprintVersion", p.mirror.blueprint_version()}, {"frameVersion", p.mirror.frame_version()},
                  {"snapshots", p.snapshots}, {"framesApplied", p.frames_applied}, {"blueprints", p.blueprints},
                  {"snapshotPending", snapshot_pending(p)},
                  {"refused", p.refused}, {"lastBytes", p.last_bytes}, {"lastDecodeMs", p.last_decode_ms}, {"lastApplyMs", p.last_apply_ms},
                  {"frames", p.frames}, {"drawMs", p.frames ? p.draw_ms_sum / static_cast<double>(p.frames) : 0.0},
                  {"covered", g_submitted_cover}, {"area", css_rect(p.area.Min.x, p.area.Min.y, p.area.GetWidth(), p.area.GetHeight())},
                  {"bars", std::move(bars)}, {"status", p.status_items},
                  {"panels", std::move(panels)}, {"controls", std::move(controls)}, {"uiPieces", std::move(ui_pieces)}});
    return stats.dump();
}

// The pieces of the last snapshot, for the runtime's workspace pieces below; null before the start.
const caliper_builder::MemoryWorkspacePieces* page_pieces() { return g_page ? &drawing_page().mirror.pieces() : nullptr; }

bool page_runtime_submitted() {
    Page& drawn = drawing_page();
    g_submitted_cover = drawn.covered;
    g_submitted_terminal = drawn.covered && drawn.terminal_cover;
    drawn.transition_cover = false;
    if (!drawn.covered) drawn.group_loading = false;
    if (g_replacement && (!drawn.covered || drawn.terminal_cover)) {
        drawn.snapshots = g_page->snapshots;
        drawn.frames_applied += g_page->frames_applied;
        drawn.blueprints += g_page->blueprints;
        drawn.frames += g_page->frames;
        drawn.draw_ms_sum += g_page->draw_ms_sum;
        drawn.refused += g_page->refused;
        drawn.last_bytes = g_page->last_bytes;
        g_page = std::move(g_replacement);
    }
    return g_submitted_cover;
}

std::string page_runtime_info() { return g_page ? page_info(*g_page).dump() : "{}"; }

std::string page_runtime_action(const char* text) {
    const json action = text ? json::parse(text, nullptr, false) : json();
    const std::string kind = string_field(action, "kind");
    if (g_page && kind == "layout-lock" && action.contains("locked") && action["locked"].is_boolean()) {
        g_page->layout->locked = action["locked"].get<bool>();
        return json{{"ok", true}}.dump();
    }
    if (g_page && (kind == "close-panel" || kind == "close-control")) {
        const std::string id = string_field(action, "id");
        if (!id.empty()) return close_leaf(*g_page, id, kind == "close-control").dump();
    }
    return close_error(caliper_codes::kCommandInvalidArgs, "The page action is invalid.", "args").dump();
}

void page_runtime_connection(int state) {
    if (g_page && state >= static_cast<int>(Connection::connecting) && state <= static_cast<int>(Connection::offline)) {
        g_page->connection = static_cast<Connection>(state);
        drawing_page().connection = g_page->connection;
        if (g_replacement && g_page->connection == Connection::offline) g_replacement->waiting = true;
    }
}

}  // namespace caliper_web

namespace caliper_host {

namespace {

// The runtime's workspace pieces in the module: the pieces of the last snapshot, whatever the
// workspace's name (blueprint_runtime.h: a host without the folder links its own definition).
class PagePieces final : public caliper_builder::WorkspacePieces {
public:
    caliper_builder::FoundPiece find(std::string_view name, std::optional<std::uint32_t> version) const override {
        static const caliper_builder::MemoryWorkspacePieces none;
        const caliper_builder::MemoryWorkspacePieces* pieces = caliper_web::page_pieces();
        return pieces ? pieces->find(name, version) : none.find(name, version);
    }
};

}  // namespace

std::unique_ptr<caliper_builder::WorkspacePieces> workspace_pieces(const std::string& workspace) {
    (void)workspace;
    return std::make_unique<PagePieces>();
}

}  // namespace caliper_host

namespace {

// JavaScript calls free() after it reads the copy.
char* copy_to_js(const std::string& text) {
    char* out = static_cast<char*>(std::malloc(text.size() + 1));
    if (out) std::memcpy(out, text.c_str(), text.size() + 1);
    return out;
}

}  // namespace

extern "C" {

// Applies one answer of page.snapshot: the command's whole envelope, as JSON text, so that its 64-bit
// numbers reach the module as written. 1 when the page took it.
EMSCRIPTEN_KEEPALIVE int caliper_views_page_apply(const char* envelope_json) {
    std::string why;
    if (!envelope_json) return 0;
    if (caliper_web::page_runtime_apply(envelope_json, &why)) return 1;
    if (!why.empty()) std::fprintf(stderr, "page.snapshot: %s\n", why.c_str());
    return 0;
}

// The arguments of the page's next page.snapshot, as JSON text: the versions it holds and its cursor
// override. The caller frees the text with free().
EMSCRIPTEN_KEEPALIVE char* caliper_views_page_request() {
    return copy_to_js(caliper_web::page_runtime_request());
}

EMSCRIPTEN_KEEPALIVE char* caliper_views_page_info() {
    return copy_to_js(caliper_web::page_runtime_info());
}

EMSCRIPTEN_KEEPALIVE char* caliper_views_page_stats() {
    return copy_to_js(caliper_web::page_runtime_stats());
}

EMSCRIPTEN_KEEPALIVE char* caliper_views_page_action(const char* action) {
    return copy_to_js(caliper_web::page_runtime_action(action));
}

EMSCRIPTEN_KEEPALIVE void caliper_views_page_connection(int state) {
    caliper_web::page_runtime_connection(state);
}

// The answer of the command that the page gave Module.onPageCommand as `ticket`: the command's whole
// envelope as JSON text, or empty when the command did not reach the app. `completed` is the response header
// X-Caliper-Completed, a whole number of at most 2^53 - 1, or 0 for none.
EMSCRIPTEN_KEEPALIVE void caliper_views_page_reply(int ticket, const char* envelope_json, double completed) {
    caliper_web::page_runtime_reply(ticket, envelope_json ? envelope_json : "",
                                    completed > 0 ? static_cast<std::uint64_t>(completed) : 0);
}

}  // extern "C"
