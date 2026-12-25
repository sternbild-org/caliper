#include "app/platform/shortcuts.h"
// builder_pane_draw.cpp: the builder pane's ImGui side (builder_pane.h), on
// the frame thread in the house style: the Sources and Primitives palettes,
// Properties, the blueprint text strip and the canvas's overlays, with the mouse
// and the keys turned into the pane's gestures.
#include "app/pages/page_capture.h"
#include "app/builder/builder_controls.h"
#include "app/builder/builder_fields.h"
#include "app/builder/builder_option_value.h"
#include "app/builder/builder_items.h"
#include "app/builder/builder_palette.h"
#include "app/builder/builder_pane.h"
#include "app/builder/builder_port.h"
#include "app/builder/builder_graph_view.h"
#include "app/builder/node_editor_edit.h"

#include "protocol/caliper_codes.gen.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_theme.h"

#include <core/session/blueprint_edit.h>

#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_input.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

namespace caliper_host {

namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;
using nlohmann::json;
using blueprint::Primitive;
using builder_controls::button_at;
using builder_controls::button_width;
using builder_controls::caps;
using builder_controls::extent;
using builder_controls::fit;
using builder_controls::flag_box;
using builder_controls::header_strip;
using builder_controls::kCommandLabel;
using builder_controls::put;
using builder_controls::rr;
using builder_controls::sr;
using builder_controls::v2;
using builder_option::fmt_number;
using builder_option::parse_int;

// ---- the ImGui side's state ---------------------------------------------------------------

struct BuilderTextStrip {
    struct Actions {
        std::function<void(bool)> set_editing;
        std::function<void()> begin_edit;
        std::function<void(const std::string&)> set_draft;
        std::function<void()> end_edit;
        std::function<const std::string&()> text;
        std::function<void()> finish_scroll;
    };

    const BuilderDraft& draft;
    const std::optional<caliper_builder::OpenBlueprint>& open;
    const BlueprintLook& look;
    const BuilderPaneMetrics& metrics;
    BuilderItems& items;
    BuilderFields& fields;

    void draw(const BlueprintRect& rect, const Actions& actions) const;
};

struct BuilderPane::Draw {
    BlueprintLook look;
    BuilderPaneMetrics m;
    BuilderItems items;
    BuilderFields fields;
    float strip_px = 0.0f;
    BuilderGraphView graph;

    const std::string& item(const std::string& name, const ImRect& r) {
        return items.put(name, sr(r));
    }
    float ui_h() const { return extent(look.ui, look.ui_size, "Ag").y; }
    float mono_h() const { return extent(look.mono, look.mono_size, "Ag").y; }
    float small_h() const { return extent(look.ui, look.small_size, "Ag").y; }
};

BuilderPane::BuilderPane(std::unique_ptr<BuilderPort> port, Options options)
    : port_(std::move(port)), options_(std::move(options)), gesture_(options_.group_prefix) {
    update();
}

BuilderPane::~BuilderPane() = default;

const std::string& BuilderPane::selected_graph_node() const {
    static const std::string kEmpty;
    return draw_ ? draw_->graph.selection().node() : kEmpty;
}

void BuilderPane::set_graph_mode(bool on) {
    if (!on) {
        graph_mode_ = false;
        if (draw_) draw_->graph.leave();
        return;
    }
    if (!node_editor_enabled()) return;
    graph_mode_ = true;
    canvas_input_.enter_graph();
    end_gesture();
}

void BuilderPane::piece_item(const std::string& name) {
    draw_->item(name, ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax()));
}

void BuilderPane::clear_item_rects() {
    if (draw_) draw_->items.clear();
}

bool BuilderPane::item_rect(const std::string& name, BlueprintRect* out) const {
    const auto* rect = draw_ ? draw_->items.find(name) : nullptr;
    if (!rect) return false;
    if (out) *out = *rect;
    return true;
}

std::vector<std::string> BuilderPane::item_names() const {
    return draw_ ? draw_->items.names() : std::vector<std::string>{};
}

BuilderPaneLayout BuilderPane::layout(const ImRect& area, float text_scale) const {
    BuilderPaneLayoutInput in;
    in.area = sr(area);
    in.build = build_;
    in.text_open = text_open_;
    in.chat = chat_open_ && chat_draw_;
    if (layout_rule_) return layout_rule_(in, text_scale);
    return compute_builder_pane_layout(in, BuilderPaneMetrics::for_text_scale(text_scale));
}

void BuilderPane::set_chat(bool open, std::function<void(const BlueprintRect&)> draw) {
    chat_open_ = open;
    chat_draw_ = std::move(draw);
}

// ---- the page bar and the keys ------------------------------------------------------------

namespace {

using caliper_host::shortcuts::chord;

struct BarItem {
    const char* name;
    std::string key;
    const char* label;
};

constexpr float kBarGap = 6.0f;

std::vector<BarItem> bar_items(bool build) {
    std::vector<BarItem> items = {{"bar:build", "", "Build"}, {"bar:lock", "", "Lock Layout"}};
    if (build) {
        items.push_back({"bar:text", "", "Text"});
        items.push_back({"bar:undo", chord("Z"), "Undo"});
        items.push_back({"bar:redo", chord("Z", true), "Redo"});
        items.push_back({"bar:save", chord("S"), "Save"});
    }
    return items;
}

}  // namespace

float BuilderPane::compact_bar_width() {
    return sternbild::key_button_width("Build") + kBarGap + sternbild::key_button_width("More");
}

void BuilderPane::clear_page_bar_items() {
    if (draw_) draw_->items.clear_bar();
}

void BuilderPane::page_bar(float max_width, bool in_popup) {
    if (!draw_) draw_ = std::make_unique<Draw>();
    update();
    clear_page_bar_items();
    const auto items = bar_items(build_);
    float width = kBarGap * static_cast<float>(items.size() - 1);
    for (const auto& item : items) width += sternbild::key_button_width(item.label);
    const bool compact = width > max_width;
    const auto draw_item = [&](const BarItem& it, bool in_popup) {
        bool enabled = true, on = false;
        const char* detail = nullptr;
        const std::string name = it.name;
        if (name == "bar:build") on = build_;
        else if (name == "bar:lock") {
            on = layout_locked();
            enabled = open_.has_value();
            if (enabled) detail = on ? "Layout is locked. Click to unlock." : "Lock layout and prevent closing components";
        } else if (name == "bar:text") on = text_open_;
        else if (name == "bar:undo") enabled = can_undo();
        else if (name == "bar:redo") enabled = can_redo();
        else if (name == "bar:save") enabled = open_.has_value();
        const bool clicked = caliper_ui::pressed(name,
                sternbild::key_button(it.key.c_str(), it.label, enabled, detail), enabled);
        const ImRect r(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        draw_->item(it.name, r);
        if (on) ImGui::GetWindowDrawList()->AddRect(r.Min, r.Max, sternbild::col::bronze, 0.0f, 0, 1.0f);
        if (!clicked) return;
        if (in_popup) ImGui::CloseCurrentPopup();
        if (name == "bar:build") set_build_mode(!build_);
        else if (name == "bar:lock") set_layout_locked(!layout_locked());
        else if (name == "bar:text") text_open_ = !text_open_;
        else if (name == "bar:undo") undo();
        else if (name == "bar:redo") redo();
        else if (name == "bar:save") save();
    };
    if (in_popup) {
        for (const auto& item : items) draw_item(item, true);
        return;
    }
    draw_item(items.front(), false);
    if (compact) {
        ImGui::SameLine(0.0f, kBarGap);
        if (caliper_ui::pressed("bar:more", sternbild::key_button("", "More"))) ImGui::OpenPopup("Builder actions");
        draw_->item("bar:more", ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax()));
        if (ImGui::BeginPopup("Builder actions")) {
            for (size_t i = 1; i < items.size(); ++i) draw_item(items[i], true);
            ImGui::EndPopup();
        }
    } else {
        for (size_t i = 1; i < items.size(); ++i) {
            ImGui::SameLine(0.0f, kBarGap);
            draw_item(items[i], false);
        }
    }
}

bool BuilderPane::error_status_item() const {
    if (!build_ || !error_ || error_.code == caliper_codes::kBuilderNothing) return false;
    sternbild::status_item(error_.code.c_str());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", error_.message.c_str());
    return true;
}

bool BuilderPane::keys(bool escape) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool typing = io.WantTextInput;
    if (!build_) {
        // The dashboard page: undo and redo, so a panel removed there comes back.
        if (!typing && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z)) redo();
        else if (!typing && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z)) undo();
        return false;
    }
    if (!typing && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z)) redo();
    else if (!typing && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z)) undo();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S)) save();
    if (!typing && !graph_mode() && !selection_.panel().empty() &&
        (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)))
        remove_focused();
    if (!typing && graph_mode() &&
        (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)))
        graph_delete_selection();
    if (!escape) return false;
    if (canvas_input_.cancel()) return true;
    if (editing()) {
        set_editing(false);
        return true;
    }
    if (!selection_.source().empty()) {
        selection_.focus_source({});
        return true;
    }
    return false;   // the page gives up a panel's focus, then goes Home
}

// ---- the canvas -----------------------------------------------------------------------------

namespace {

// The rectangle where a plan's panel lands: the layout of the blueprint it
// makes, laid out on the canvas.
bool landing_rect(const PanePlan& plan, const BlueprintRect& canvas, const BuilderPaneMetrics&, float scale, BlueprintRect* out) {
    if (!plan.after || plan.placed.empty()) return false;
    const auto root = cb::effective_layout(*plan.after);
    if (!root) return false;
    const BlueprintLayout l = compute_blueprint_layout(*root, *plan.after, canvas, BlueprintLayoutMetrics::for_text_scale(scale));
    const BlueprintLayoutPanel* p = l.find(plan.placed);
    if (!p) return false;
    *out = p->rect;
    return true;
}

std::string payload_label(const BuilderPane& pane, const DragPayload& d) {
    switch (d.kind) {
        case DragPayload::Kind::source: {
            const PaneSource* r = pane.find_source(d.source);
            return r ? r->name : d.source;
        }
        case DragPayload::Kind::column: {
            const PaneSource* r = pane.find_source(d.source);
            return (r ? r->name : d.source) + "." + d.column;
        }
        case DragPayload::Kind::primitive: return pane_primitive_noun(d.primitive);
        case DragPayload::Kind::panel: return d.panel;
        case DragPayload::Kind::none: break;
    }
    return {};
}

}  // namespace

void BuilderPane::draw(const ImRect& area, BlueprintRuntime& runtime, const BlueprintLook& look, std::string* focus,
                       PageCapture* capture) {
    if (focus && *focus != selection_.page_focus()) focus_panel(*focus);   // the page changed it
    draw_body(area, runtime, look, capture);
    if (focus) *focus = selection_.sync_page();
}

void BuilderPane::draw_body(const ImRect& area, BlueprintRuntime& runtime, const BlueprintLook& look,
                            PageCapture* capture) {
    if (!draw_) draw_ = std::make_unique<Draw>();
    Draw& d = *draw_;
    d.look = look;
    d.m = BuilderPaneMetrics::for_text_scale(look.text_scale);
    d.items.clear_body();
    update();
    if (open_) drop_.refresh(open_->text);
    if (open_) runtime.set_blueprint(open_->blueprint);
    // An empty canvas says how to start in build mode (canvas_hint()).
    runtime.set_empty_hint(canvas_hint());
    if (!build_) {
        PageCapture::Scope content(capture);
        runtime.draw(area, look);
        return;
    }
    const BuilderPaneLayout L = layout(area, look.text_scale);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (const auto& r : L.rules) dl->AddRectFilled(v2(r.x, r.y), v2(r.right(), r.bottom()), look.rule);
    BlueprintRect canvas = L.canvas;
    const bool graph_enabled = node_editor_enabled();
    if (graph_enabled) {
        const auto bar = d.graph.bar(L.canvas, look, graph_mode(), open_ ? &*open_ : nullptr,
                                     pieces_, pieces_revision_, *port_, d.items);
        if (bar.set_graph_mode) set_graph_mode(bar.next_graph_mode);
        if (bar.reset_view) d.graph.reset_view();
        if (bar.open_add_menu) d.graph.open_add(d.items);
        if (bar.auto_layout) graph_auto_layout();
        canvas = bar.body;
    }
    const float strip = blueprint_panel_strip_height(look, true, 1000.0f);
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;

    if (graph_mode()) {
        canvas_input_.clear_claims();
        d.item("canvas", rr(canvas));
        PageCapture::Scope content(capture);
        draw_graph(canvas);
    } else {
    // ---- the canvas: the runtime's own drawing; the page's controls over
    // its panels claim their rectangles while it draws (claim_canvas()).
    canvas_input_.clear_claims();
    {
        PageCapture::Scope content(capture);
        runtime.draw(rr(canvas), look);
    }
    const BlueprintLayout& lay = runtime.layout();
    for (const auto& p : lay.panels) {
        if (caliper_ui::ControlPress::take(d.item("panel:" + p.id, rr(p.rect)))) focus_panel(p.id);
        if (!p.tab) d.item("header:" + p.id, ImRect(v2(p.rect.x, p.rect.y), v2(p.rect.right(), p.rect.y + strip)));
    }
    for (const auto& s : lay.splits)
        if (s.children == 2) d.item("divider:" + s.path, rr(s.divider));
    d.item("canvas", rr(canvas));
    // Focus follows a panel that went away.
    if (!selection_.panel().empty() && !lay.find(selection_.panel())) {
        if (!open_ || !open_->blueprint.find_panel(selection_.panel())) selection_.focus_panel({});
    }

    // ---- the canvas's input: focus, a strip's drag, a divider's drag.
    const auto [grip, header] = canvas_input_.update(
        lay, canvas, d.m, mouse.x, mouse.y, strip, look.text_scale, layout_locked(),
        {[this](const std::string& id) { focus_panel(id); },
         [this](const std::string& key) { begin_gesture(key); },
         [this] { end_gesture(); },
         [this](const std::string& path, double ratio) { set_ratio(path, ratio); },
         [this](const std::string& id) { return (int)drop_slots(id).size(); },
         [this](const DragPayload& payload, const DropHit& hit) { drop(payload, hit); }});

    // ---- the canvas's overlays, above the panels: the strip under the
    // pointer, the divider, where a drop lands.
    ImGui::SetCursorScreenPos(v2(canvas.x, canvas.y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, v2(0, 0));
    if (ImGui::BeginChild("##builder.overlay", v2(std::max(1.0f, canvas.w), std::max(1.0f, canvas.h)), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
                              ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings)) {
        ImDrawList* ol = ImGui::GetWindowDrawList();
        const float s = look.text_scale;
        // The focused panel's frame.
        if (const BlueprintLayoutPanel* fp = selection_.panel().empty() ? nullptr : lay.find(selection_.panel()))
            ol->AddRect(v2(fp->rect.x, fp->rect.y), v2(fp->rect.right(), fp->rect.bottom()), look.accent, 0.0f, 0, 1.0f);
        // A strip that can be dragged, under the pointer.
        if (!header.empty() && dragging().kind == DragPayload::Kind::none && !canvas_input_.dividing()) {
            if (const BlueprintLayoutPanel* hp = lay.find(header))
                ol->AddRectFilled(v2(hp->rect.x, hp->rect.y + strip - 1.0f), v2(hp->rect.right(), hp->rect.y + strip),
                                  look.secondary);
        }
        // The divider under the pointer or being dragged, with its ratio.
        const BlueprintLayoutSplit* shown = grip;
        if (canvas_input_.dividing())
            for (const auto& x : lay.splits)
                if (x.path == canvas_input_.divider()) shown = &x;
        if (shown) {
            // The divider, three pixels wide while it is held or under the
            // pointer, and the ratio beside the pointer on the first child's
            // side, clear of the strips.
            const BlueprintRect g = shown->divider;
            const float grow = 1.0f;
            ol->AddRectFilled(v2(g.x - (shown->horizontal ? grow : 0.0f), g.y - (shown->horizontal ? 0.0f : grow)),
                              v2(g.right() + (shown->horizontal ? grow : 0.0f), g.bottom() + (shown->horizontal ? 0.0f : grow)),
                              look.accent);
            if (canvas_input_.dividing()) {
                char buf[16];
                std::snprintf(buf, sizeof buf, "%.2f", canvas_input_.ratio());
                const ImVec2 ts = extent(look.mono, look.mono_size, buf);
                const float pad = std::round(5.0f * s);
                const ImVec2 p = shown->horizontal ? v2(g.x - pad * 3.0f - ts.x, std::round(mouse.y - ts.y * 0.5f))
                                                   : v2(std::round(mouse.x + pad * 3.0f), g.y - pad * 3.0f - ts.y);
                const ImRect box(v2(p.x - pad, p.y - pad * 0.5f), v2(p.x + ts.x + pad, p.y + ts.y + pad * 0.5f));
                ol->AddRectFilled(box.Min, box.Max, look.deep);
                ol->AddRect(box.Min, box.Max, look.accent, 0.0f, 0, 1.0f);
                put(ol, look.mono, look.mono_size, p, look.text, buf);
                d.item("ratio", box);
            }
        }
        // Where a drop lands.
        if (dragging().kind != DragPayload::Kind::none && drop_hit().zone != DropZone::none) {
            const bool source = dragging().kind == DragPayload::Kind::source || dragging().kind == DragPayload::Kind::column;
            const PanePlan& plan = drop_.preview(drop_planner(), dragging(), drop_hit());
            // A source over a panel: its slots as rows, the ones it fits in
            // parchment, the hovered one outlined.
            if (source && !drop_hit().panel.empty() && (drop_hit().zone == DropZone::slot || drop_hit().zone == DropZone::centre ||
                                                   drop_hit().zone == DropZone::edge)) {
                const BlueprintLayoutPanel* hp = lay.find(drop_hit().panel);
                const std::vector<PaneSlot> slots = drop_slots(drop_hit().panel);
                if (hp) {
                    const std::vector<BlueprintRect> rows = drop_slot_rows(hp->rect, hp->tab ? 0.0f : strip, (int)slots.size(), d.m);
                    for (size_t i = 0; i < rows.size(); ++i) {
                        DropHit sh = drop_hit();
                        sh.zone = DropZone::slot;
                        sh.slot = (int)i;
                        const bool fits = !drop_.preview(drop_planner(), dragging(), sh).refusal;
                        const bool on = drop_hit().zone == DropZone::slot && drop_hit().slot == (int)i;
                        const ImRect r = rr(rows[i]);
                        d.item("slot:" + std::string(slots[i].name), r);
                        ol->AddRectFilled(r.Min, r.Max, on && fits ? look.plate_hover : look.deep);
                        ol->AddRect(r.Min, r.Max, on ? (fits ? look.accent : look.secondary) : look.rule, 0.0f, 0, 1.0f);
                        const float pad = std::round(10.0f * s);
                        const float ty = r.Min.y + (r.GetHeight() - d.mono_h()) * 0.5f;
                        put(ol, look.mono, look.mono_size, v2(r.Min.x + pad, ty), fits ? look.text : look.faint, slots[i].name);
                        if (slots[i].required) {
                            const float w = extent(look.mono, look.mono_size, slots[i].name).x;
                            put(ol, look.mono, look.mono_size, v2(r.Min.x + pad + w + 2.0f, ty), look.faint, "*");
                        }
                    }
                }
            }
            BlueprintRect land;
            if (drop_hit().zone == DropZone::slot) {
                // The slot row is the target; nothing moves.
            } else if (landing_rect(plan, canvas, d.m, look.text_scale, &land)) {
                const ImRect r = rr(land);
                if (!plan.refusal) ol->AddRectFilled(r.Min, r.Max, sternbild::with_alpha(look.accent, 34));
                ol->AddRect(v2(r.Min.x + 1.0f, r.Min.y + 1.0f), v2(r.Max.x - 1.0f, r.Max.y - 1.0f),
                            plan.refusal ? look.secondary : look.accent, 0.0f, 0, 2.0f);
                d.item("landing", r);
            } else if (drop_hit().zone == DropZone::empty) {
                const ImRect r = rr(canvas);
                ol->AddRect(v2(r.Min.x + 1.0f, r.Min.y + 1.0f), v2(r.Max.x - 1.0f, r.Max.y - 1.0f),
                            plan.refusal ? look.secondary : look.accent, 0.0f, 0, 2.0f);
                d.item("landing", r);
            }
            if (plan.refusal && !plan.refusal.message.empty() && drop_hit().zone != DropZone::slot)
                ImGui::SetTooltip("%s", plan.refusal.message.c_str());
            if (drop_hit().zone == DropZone::slot) {
                const auto* slot = drop_.find(dragging(), drop_hit());
                if (slot && slot->refusal) ImGui::SetTooltip("%s", slot->refusal.message.c_str());
            }
        }
        // An empty canvas shows the runtime's own state, "No panels", with
        // how to start under it (canvas_hint()).
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    }

    // ---- the columns and the strip.
    if (L.left) {
        const BuilderPalette::Actions actions{
            [this](std::optional<Primitive> p) -> const PanePlan& { return drop_.add(drop_planner(), p); },
            [this](std::optional<Primitive> p) { if (p) add_primitive(*p); else add_selected(); },
            [this](const std::string& key, const std::string& column) { select(key, column); },
            [this](DragPayload payload, float x, float y) { canvas_input_.press(std::move(payload), x, y); },
            [this](const std::string& text) { set_filter(text); },
            [this](const std::string& key) { toggle_expanded(key); },
            [this](bool all) { set_show_all_runs(all); },
            [this](const json& pin) { piece_dialog_.select(pin); },
            [this] { draw_piece_actions(); },
            [this] { open_file_prompt(); },
            [this](const std::string& key, float x, float w) { inspector_.widget_under(key, x, w); }};
        const BuilderPalette palette{*this, inspector_.hooks(), pieces_, piece_commands_, canvas_input_,
                                     d.look, d.m, d.items, d.fields, actions};
        palette.draw_sources(L.sources, piece_list_.has_value());
        palette.draw_primitives(L.primitives);
    }
    if (L.right)
        inspector_.draw(L.properties, *this, runtime, d.look, d.m, d.items, d.fields, blueprint_shapes_);
    if (L.chat && chat_draw_) {
        d.item("chat", rr(L.chat_rect));
        chat_draw_(L.chat_rect);
    }
    if (L.strip) {
        const BuilderTextStrip strip_view{draft_, open_, d.look, d.m, d.items, d.fields};
        strip_view.draw(L.strip_rect, {
            [this](bool on) { set_editing(on); },
            [this] { begin_gesture("text"); },
            [this](const std::string& value) { set_draft(value); },
            [this] { end_gesture(); },
            [this]() -> const std::string& { return text(); },
            [this] { draft_.follow(-1); }});
    }

    // ---- what is dragged, by the pointer.
    if (dragging().kind != DragPayload::Kind::none) {
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        const std::string label = payload_label(*this, dragging());
        const float s = look.text_scale, pad = std::round(6.0f * s);
        const ImVec2 ts = extent(look.mono, look.mono_size, label);
        const ImVec2 p(std::round(mouse.x + 14.0f * s), std::round(mouse.y + 10.0f * s));
        fg->AddRectFilled(p, v2(p.x + ts.x + 2.0f * pad, p.y + ts.y + pad), look.plate);
        fg->AddRect(p, v2(p.x + ts.x + 2.0f * pad, p.y + ts.y + pad), look.accent, 0.0f, 0, 1.0f);
        put(fg, look.mono, look.mono_size, v2(p.x + pad, p.y + pad * 0.5f), look.text, label);
    }
}

void BuilderPane::draw_graph(const BlueprintRect& rect) {
    Draw& d = *draw_;
    NodeEditorCallbacks cb;
    cb.focus_panel = [this](const std::string& id) { focus_panel(id); };
    cb.focus_source = [this](const std::string& key) { select(key); };
    cb.clear_focus = [this]() { clear_focus(); };
    cb.connect_pins = [this](const std::string& fn, const std::string& fp, const std::string& tn,
                             const std::string& tp) { return graph_connect(fn, fp, tn, tp); };
    cb.disconnect_edge = [this](const GraphEdge& edge) { return graph_disconnect(edge); };
    cb.delete_nodes = [this](const std::vector<std::string>& keys) { return graph_delete_nodes(keys); };
    cb.commit_positions = [this](const std::map<std::string, std::pair<double, double>>& pos) {
        return graph_commit_positions(pos);
    };
    cb.add_node = [this](const NodeAddRequest& req) { return graph_add_node(req); };
    cb.set_live_state = [this](const std::string& state_id, const nlohmann::json& value) {
        return graph_set_live_state(state_id, value);
    };
    cb.set_live_control = [this](const std::string& control_id, const nlohmann::json& value) {
        return graph_set_live_control(control_id, value);
    };
    cb.trigger_live_control = [this](const std::string& control_id) {
        return graph_trigger_live_control(control_id);
    };
    for (const auto& r : sources()) {
        if (r.group != PaneSource::Group::blueprint && r.group != PaneSource::Group::piece && !r.catalog.empty()) {
            cb.catalog_ids.push_back(r.catalog);
        }
    }
    d.graph.draw(rect, d.look, open_ ? &*open_ : nullptr, pieces_, pieces_revision_, selection_, cb, d.items);
}

BuilderGraphView* BuilderPane::graph_view() {
    return draw_ ? &draw_->graph : nullptr;
}

// ---- the blueprint text --------------------------------------------------------------------------

void BuilderTextStrip::draw(const BlueprintRect& rect, const Actions& actions) const {
    const BlueprintLook& L = look;
    const auto item = [&](const std::string& key, const ImRect& bounds) -> const std::string& {
        return items.put(key, sr(bounds));
    };
    const float s = L.text_scale;
    ImGui::SetCursorScreenPos(v2(rect.x, rect.y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, v2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, v2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, L.deep);
    if (ImGui::BeginChild("##builder.text", v2(rect.w, rect.h), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImRect head(v2(rect.x, rect.y), v2(rect.right(), rect.y + metrics.header));
        std::string sub;
        if (open) sub = open->path.value_or("unsaved");
        if (draft.pending())
            sub = std::to_string(draft.diagnostics().size()) + (draft.diagnostics().size() == 1 ? " error" : " errors");
        header_strip(L, dl, head, "Blueprint text", sub);
        {
            const std::string label = draft.editing() ? "Done" : "Edit";
            const float w = button_width(L, label), h = std::round(metrics.header - 6.0f * s);
            const ImRect b(v2(head.Max.x - std::round(6.0f * s) - w, head.Min.y + std::round(3.0f * s)),
                           v2(head.Max.x - std::round(6.0f * s), head.Min.y + std::round(3.0f * s) + h));
            if (caliper_ui::pressed(item("text:edit", b),
                    button_at(L, "##text.edit", b, label, open.has_value(), draft.editing(), draft.editing() ? "Esc" : nullptr), open.has_value())) actions.set_editing(!draft.editing());
        }
        const float gutter = std::round(extent(L.mono, L.mono_size, "000").x + 18.0f * s);
        const ImRect body(v2(rect.x, head.Max.y), v2(rect.right(), rect.bottom()));
        const float line_h = std::round(extent(L.mono, L.mono_size, "Ag").y + 2.0f * s);
        std::map<int, const blueprint::Diagnostic*> marks;
        for (const auto& g : draft.diagnostics())
            if (g.line > 0 && !marks.count(g.line)) marks[g.line] = &g;
        item("text:body", body);
        float scroll_y = 0.0f;
        const float top_pad = std::round(4.0f * s);
        if (draft.editing()) {
            // The draft in an editor; the gutter's numbers follow its scroll.
            const ImRect ed(v2(body.Min.x + gutter, body.Min.y + top_pad), v2(body.Max.x - std::round(4.0f * s), body.Max.y));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, v2(0.0f, 0.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, v2(0.0f, 2.0f * s));
            const Field f = fields.text_field(L, "text:body", "##text.draft", ed, draft.text(), "", true, true);
            ImGui::PopStyleVar(2);
            if (f.activated) actions.begin_edit();
            if (f.changed) actions.set_draft(f.value);
            if (f.deactivated) actions.end_edit();
            // The editor's own window, for its scroll.
            const ImGuiID id = ImGui::GetID("##text.draft");
            char name[512];
            std::snprintf(name, sizeof name, "%s/%s_%08X", ImGui::GetCurrentWindow()->Name, "##text.draft", id);
            if (ImGuiWindow* w = ImGui::FindWindowByName(name)) scroll_y = w->Scroll.y;
            const float eh = ImGui::GetFontSize();
            (void)eh;
            const float lh = extent(L.mono, L.mono_size, "Ag").y + 2.0f * s;
            ImGui::PushClipRect(body.Min, body.Max, true);
            int lines = 1;
            for (char c : draft.text())
                if (c == '\n') ++lines;
            for (int i = 0; i < lines; ++i) {
                const float y = ed.Min.y + (float)i * lh - scroll_y;
                if (y + lh < body.Min.y || y > body.Max.y) continue;
                const auto mk = marks.find(i + 1);
                char num[16];
                std::snprintf(num, sizeof num, "%d", i + 1);
                const float nw = extent(L.mono, L.mono_size, num).x;
                if (mk != marks.end()) {
                    dl->AddRectFilled(v2(body.Min.x, y), v2(body.Min.x + gutter - std::round(6.0f * s), y + lh), L.plate_hover);
                    dl->AddRectFilled(v2(body.Min.x, y), v2(body.Min.x + 2.0f, y + lh), L.text);
                    if (ImGui::IsMouseHoveringRect(v2(body.Min.x, y), v2(body.Max.x, y + lh)))
                        ImGui::SetTooltip("%s  %s", mk->second->code.c_str(), mk->second->message.c_str());
                    // The code at the line's right end.
                    const ImVec2 cs = extent(L.mono, L.mono_size, mk->second->code);
                    put(dl, L.mono, L.mono_size, v2(body.Max.x - std::round(12.0f * s) - cs.x, y), L.secondary, mk->second->code);
                }
                put(dl, L.mono, L.mono_size, v2(body.Min.x + gutter - std::round(12.0f * s) - nw, y),
                     mk != marks.end() ? L.text : L.faint, num);
            }
            ImGui::PopClipRect();
        } else {
            // The open blueprint's canonical text, read-only, scrolling.
            ImGui::SetCursorScreenPos(body.Min);
            if (ImGui::BeginChild("##text.view", body.GetSize(), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground)) {
                ImDrawList* vdl = ImGui::GetWindowDrawList();
                const std::string& t = actions.text();
                std::vector<std::pair<size_t, size_t>> lines;
                size_t at = 0;
                while (at <= t.size()) {
                    size_t end = t.find('\n', at);
                    if (end == std::string::npos) end = t.size();
                    if (at == t.size() && end == t.size() && !lines.empty()) break;
                    lines.emplace_back(at, end);
                    at = end + 1;
                }
                ImGui::Dummy(v2(1.0f, top_pad));
                ImGuiListClipper clip;
                clip.Begin((int)lines.size(), line_h);
                while (clip.Step()) {
                    for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
                        const ImVec2 p = ImGui::GetCursorScreenPos();
                        char num[16];
                        std::snprintf(num, sizeof num, "%d", i + 1);
                        const float nw = extent(L.mono, L.mono_size, num).x;
                        put(vdl, L.mono, L.mono_size, v2(p.x + gutter - std::round(12.0f * s) - nw, p.y), L.faint, num);
                        const std::string line = t.substr(lines[(size_t)i].first, lines[(size_t)i].second - lines[(size_t)i].first);
                        // Keys in secondary, values in parchment, table heads in parchment.
                        const size_t eq = line.find(" = ");
                        const float x = p.x + gutter;
                        if (!line.empty() && line.find_first_not_of(' ') != std::string::npos &&
                            line[line.find_first_not_of(' ')] == '[') {
                            put(vdl, L.mono, L.mono_size, v2(x, p.y), L.text, line);
                        } else if (eq != std::string::npos) {
                            const std::string k = line.substr(0, eq + 3);
                            put(vdl, L.mono, L.mono_size, v2(x, p.y), L.secondary, k);
                            put(vdl, L.mono, L.mono_size, v2(x + extent(L.mono, L.mono_size, k).x, p.y), L.text, line.substr(eq + 3));
                        } else {
                            put(vdl, L.mono, L.mono_size, v2(x, p.y), L.text, line);
                        }
                        ImGui::Dummy(v2(std::max(1.0f, gutter + extent(L.mono, L.mono_size, line).x), line_h));
                    }
                }
                // The last change comes into view: a line below the view ends
                // it with two lines after, one above starts it.
                if (draft.follow_line() >= 0) {
                    const float y = top_pad + (float)draft.follow_line() * line_h;
                    const float top = ImGui::GetScrollY(), view = ImGui::GetWindowHeight();
                    if (y < top) ImGui::SetScrollY(std::max(0.0f, y - line_h));
                    else if (y + line_h > top + view) ImGui::SetScrollY(y + 3.0f * line_h - view);
                    actions.finish_scroll();
                }
            }
            ImGui::EndChild();
        }
        dl->AddRectFilled(v2(body.Min.x + gutter - std::round(6.0f * s), body.Min.y), v2(body.Min.x + gutter - std::round(5.0f * s), body.Max.y),
                          L.rule_faint);
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

}  // namespace caliper_host
