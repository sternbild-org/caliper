// Each palette reports a choice after the rows that use the current selection.
#include "app/builder/builder_palette.h"

#include "app/builder/builder_controls.h"
#include "app/platform/shortcuts.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_input.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <utility>

namespace caliper_host {

namespace blueprint = caliper_builder::blueprint;
using builder_controls::button_at;
using builder_controls::button_width;
using builder_controls::caps;
using builder_controls::extent;
using builder_controls::fit;
using builder_controls::header_strip;
using builder_controls::kCommandLabel;
using builder_controls::put;
using builder_controls::rr;
using builder_controls::sr;
using builder_controls::v2;
using shortcuts::chord;

void BuilderPalette::draw_sources(const BlueprintRect& rect, bool scanning) const {
    if (scanning || commands.pending()) {
        const auto gate = caliper::source_gate({{"Workspace pieces", "", caliper::SourceState::pending, {}}});
        const ImRect area = rr(rect);
        caliper_ui::draw_ui_loading_state(area.Min, area.Max, gate, caliper_ui::sternbild_ui_look());
        actions.draw_piece_actions();
        return;
    }
    const BlueprintLook& L = look;
    const auto record = [&](const std::string& key, const ImRect& bounds) -> const std::string& {
        return items.put(key, sr(bounds));
    };
    const float s = L.text_scale;
    bool open_piece_menu = false;
    ImGui::SetCursorScreenPos(v2(rect.x, rect.y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, v2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, v2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, L.ground);
    if (ImGui::BeginChild("##builder.sources", v2(rect.w, rect.h), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImRect head(v2(rect.x, rect.y), v2(rect.right(), rect.y + m.header));
        int count = 0;
        for (const auto& r : pane.sources())
            if (r.group != PaneSource::Group::blueprint) ++count;
        header_strip(L, dl, head, "Sources", std::to_string(count));
        // Add: the selection as a panel of its default primitive.
        {
            const char* label = "Add";
            const float w = button_width(L, label), h = std::round(m.header - 6.0f * s);
            const ImRect b(v2(head.Max.x - std::round(6.0f * s) - w, head.Min.y + std::round(3.0f * s)),
                           v2(head.Max.x - std::round(6.0f * s), head.Min.y + std::round(3.0f * s) + h));
            const PanePlan* plan = nullptr;
            if (!pane.selected().empty()) {
                plan = &actions.plan(std::nullopt);
            }
            const bool ok = plan && !plan->refusal;
            const char* detail = plan && plan->refusal ? plan->refusal.message.c_str() : nullptr;
            if (caliper_ui::pressed(record("add:sources", b),
                    button_at(L, "##sources.add", b, label, ok, false, "Enter", detail), ok))
                actions.add(std::nullopt);
        }
        // The filter: a ruled line.
        const float pad = m.pad;
        const ImRect fr(v2(rect.x + pad, head.Max.y + std::round(2.0f * s)), v2(rect.right() - pad, head.Max.y + m.row + std::round(2.0f * s)));
        const Field f = fields.text_field(L, record("filter", fr), "##sources.filter", fr, pane.filter(), "Filter", false);
        if (f.changed) actions.set_filter(f.value);
        // The rows, scrolling.
        const float list_y = fr.Max.y + std::round(4.0f * s);
        ImGui::SetCursorScreenPos(v2(rect.x, list_y));
        if (ImGui::BeginChild("##sources.list", v2(rect.w, std::max(1.0f, rect.bottom() - list_y)), ImGuiChildFlags_None,
                              ImGuiWindowFlags_NoBackground)) {
            ImGuiWindow* list = ImGui::GetCurrentWindowRead();
            // When the list fits, the rule beside it keeps the drag outside the rows.
            record("scroll:sources",
                   list->ScrollbarY ? ImGui::GetWindowScrollbarRect(list, ImGuiAxis_Y)
                                    : ImRect(v2(list->InnerRect.Max.x, list->InnerRect.Min.y), list->InnerRect.Max));
            ImDrawList* ldl = ImGui::GetWindowDrawList();
            const float row = m.row;
            const float w = ImGui::GetContentRegionAvail().x;
            // Made again only when the rows, the filter, an expansion or Show
            // all changed; a click below changes them after the loop.
            const std::vector<PaneListItem>& items = pane.list_items();
            int last_group = -1;
            const ImGuiIO& io = ImGui::GetIO();
            bool want_add = false;   // run after the rows: an add rebuilds them
            std::string want_toggle;  // a run opened or closed, after the rows
            bool want_more = false;   // Show all or Show fewer, after the rows
            if (pieces.contains("usage_warning"))
                ImGui::TextWrapped("%s", pieces.at("usage_warning").get_ref<const std::string&>().c_str());
            // The files the last drop refused: the file's name and the loader
            // store's code, its reason in the tooltip, until the next drop.
            if (!pane.refused().empty()) {
                const ImVec2 p = ImGui::GetCursorScreenPos();
                caps(L, ldl, v2(p.x + pad, p.y + std::round(row * 0.45f) - 1.0f), L.faint, "Refused");
                ImGui::Dummy(v2(w, std::round(row * 1.15f)));
                for (size_t i = 0; i < pane.refused().size(); ++i) {
                    const BuilderPane::Refused& f = pane.refused()[i];
                    const ImVec2 rp = ImGui::GetCursorScreenPos();
                    const ImRect rr_(rp, v2(rp.x + w, rp.y + row));
                    ImGui::PushID((int)i);
                    ImGui::InvisibleButton("##refused", rr_.GetSize());
                    const bool hovered = ImGui::IsItemHovered();
                    ImGui::PopID();
                    record("refused:" + std::filesystem::path(f.path).filename().string(), rr_);
                    if (hovered) ldl->AddRectFilled(rr_.Min, rr_.Max, L.plate_hover);
                    std::string code = f.code;
                    if (code.rfind(caliper_codes::kPrefixLoader, 0) == 0)
                        code = code.substr(sizeof(caliper_codes::kPrefixLoader) - 1);
                    const float cw = std::min(extent(L.mono, L.mono_size, code).x, w * 0.5f);
                    const float x = rr_.Min.x + pad + std::round(18.0f * s);
                    put(ldl, L.ui, L.ui_size, v2(x, rr_.Min.y + (row - extent(L.ui, L.ui_size, "Ag").y) * 0.5f), L.secondary,
                        fit(L.ui, L.ui_size, std::filesystem::path(f.path).filename().string(),
                            rr_.Max.x - pad - cw - std::round(10.0f * s) - x));
                    const std::string shown = fit(L.mono, L.mono_size, code, cw + 1.0f);
                    put(ldl, L.mono, L.mono_size,
                        v2(rr_.Max.x - pad - extent(L.mono, L.mono_size, shown).x, rr_.Min.y + (row - extent(L.mono, L.mono_size, "Ag").y) * 0.5f),
                        L.faint, shown);
                    if (hovered && !f.message.empty()) ImGui::SetTooltip("%s", f.message.c_str());
                }
            }
            for (const PaneListItem& item : items) {
                const PaneSource::Group group =
                    item.kind == PaneListItem::Kind::source ? item.source->group : PaneSource::Group::metric;
                if ((int)group != last_group) {
                    last_group = (int)group;
                    const ImVec2 p = ImGui::GetCursorScreenPos();
                    caps(L, ldl, v2(p.x + pad, p.y + std::round(row * 0.45f) - 1.0f), L.faint, pane_group_label(group));
                    ImGui::Dummy(v2(w, std::round(row * 1.15f)));
                }
                if (item.kind != PaneListItem::Kind::source) {
                    // A run of metrics, which opens to them, or Show all.
                    const ImVec2 p = ImGui::GetCursorScreenPos();
                    const ImRect rowr(p, v2(p.x + w, p.y + row));
                    if (!ImGui::IsRectVisible(rowr.Min, rowr.Max)) {   // scrolled away: its space only
                        ImGui::Dummy(rowr.GetSize());
                        continue;
                    }
                    const bool run = item.kind == PaneListItem::Kind::run;
                    const std::string key = run ? "run:" + std::to_string(item.run) : std::string("runs:all");
                    ImGui::PushID(key.c_str());
                    const bool clicked = caliper_ui::pressed(key, ImGui::InvisibleButton("##run", rowr.GetSize()));
                    const bool hovered = ImGui::IsItemHovered();
                    ImGui::PopID();
                    record(key, rowr);
                    if (hovered) ldl->AddRectFilled(rowr.Min, rowr.Max, L.plate_hover);
                    float x = rowr.Min.x + pad;
                    if (run) {
                        const float a = std::round(4.0f * s);
                        const ImVec2 c(x + a, rowr.GetCenter().y);
                        if (item.open) ldl->AddTriangleFilled(v2(c.x - a, c.y - a * 0.6f), v2(c.x + a, c.y - a * 0.6f), v2(c.x, c.y + a * 0.7f), L.secondary);
                        else ldl->AddTriangleFilled(v2(c.x - a * 0.6f, c.y - a), v2(c.x - a * 0.6f, c.y + a), v2(c.x + a * 0.7f, c.y), L.secondary);
                    }
                    x += std::round(18.0f * s);
                    // A run: its id and its number of metrics; Show all: the runs in all.
                    const std::string right = run ? std::to_string(item.metrics) + (item.metrics == 1 ? " metric" : " metrics") +
                                                        "  #" + std::to_string(item.run)
                                                  : std::to_string(item.metrics) + " runs";
                    const float right_w = std::min(extent(L.mono, L.mono_size, right).x, w * 0.55f);
                    const float right_end = rowr.Max.x - pad;
                    put(ldl, L.ui, L.ui_size, v2(x, rowr.Min.y + (row - extent(L.ui, L.ui_size, "Ag").y) * 0.5f), run ? L.text : L.secondary,
                        fit(L.ui, L.ui_size, item.name, right_end - right_w - std::round(10.0f * s) - x));
                    const std::string sh = fit(L.mono, L.mono_size, right, right_w + 1.0f);
                    put(ldl, L.mono, L.mono_size,
                        v2(right_end - extent(L.mono, L.mono_size, sh).x, rowr.Min.y + (row - extent(L.mono, L.mono_size, "Ag").y) * 0.5f), L.faint, sh);
                    if (hovered && run && !item.experiment.empty()) ImGui::SetTooltip("%s", item.experiment.c_str());
                    if (clicked) {
                        if (run) want_toggle = key;
                        else want_more = true;
                    }
                    continue;
                }
                const PaneSource* r = item.source;
                const bool tabular = r->shape.tabular && !r->shape.columns.empty();
                const bool open = tabular && pane.expanded(r->key);
                const bool sel = pane.selected() == r->key && pane.selected_column().empty();
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const ImRect rowr(p, v2(p.x + w, p.y + row));
                // A closed row scrolled out of sight takes its space only, so
                // that hundreds of rows cost little.
                if (!open && !ImGui::IsRectVisible(rowr.Min, rowr.Max) &&
                    !(widget.height && widget.height("source:" + r->key, w) > 0.0f)) {
                    ImGui::Dummy(rowr.GetSize());
                    continue;
                }
                // A file just dropped offers Command at its row's right end. Its
                // target is submitted before the row's, so that it takes the
                // pointer there and the row everywhere else.
                const bool cmdk = widget.open_file && !pane.fresh_loader(r->key).empty();
                ImRect cmdk_r;
                bool cmdk_clicked = false;
                if (cmdk) {
                    const float kw = button_width(L, kCommandLabel);
                    cmdk_r = ImRect(v2(rowr.Max.x - pad - kw, rowr.Min.y + std::round(2.0f * s)),
                                    v2(rowr.Max.x - pad, rowr.Max.y - std::round(2.0f * s)));
                    ImGui::SetCursorScreenPos(cmdk_r.Min);
                    ImGui::PushID(r->key.c_str());
                    cmdk_clicked = caliper_ui::pressed(record("cmdk:source:" + r->key, cmdk_r),
                                                        ImGui::InvisibleButton("##cmdk.source", cmdk_r.GetSize()));
                    sternbild::item_help(sel ? chord("K").c_str() : nullptr, "Open the prompt for this file");
                    ImGui::PopID();
                    ImGui::SetCursorScreenPos(p);
                }
                ImGui::PushID(r->key.c_str());
                const bool piece = group == PaneSource::Group::piece;
                const float actions_x = rowr.Max.x - row;
                ImGui::InvisibleButton("##row", v2(piece ? std::max(1.0f, w - row) : w, row));
                const bool hovered = ImGui::IsItemHovered();
                if (piece && !commands.pending() && hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
                    actions.select_piece(r->piece);
                    open_piece_menu = true;
                }
                // Only pointer input starts a drag or targets the disclosure.
                const bool down = ImGui::IsItemActivated();
                const float arrow_w = std::round(18.0f * s) + pad + (item.nested ? std::round(12.0f * s) : 0.0f);
                const bool disclosure = down && tabular && io.MousePos.x < rowr.Min.x + arrow_w;
                if (disclosure) actions.toggle_expanded(r->key);
                if (caliper_ui::pressed(record("source:" + r->key, rowr), down && !disclosure)) actions.select(r->key, {});
                if (down && !disclosure) {
                    DragPayload payload;
                    payload.kind = DragPayload::Kind::source;
                    payload.source = r->key;
                    actions.press(std::move(payload), io.MousePos.x, io.MousePos.y);
                }
                if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) want_add = true;
                ImGui::PopID();
                if (sel) ldl->AddRectFilled(rowr.Min, rowr.Max, L.plate);
                else if (hovered) ldl->AddRectFilled(rowr.Min, rowr.Max, L.plate_hover);
                if (sel) ldl->AddRectFilled(rowr.Min, v2(rowr.Min.x + 2.0f, rowr.Max.y), L.accent);
                // A run's metric is drawn under its run, by its tag.
                float x = rowr.Min.x + pad + (item.nested ? std::round(12.0f * s) : 0.0f);
                if (tabular) {
                    // ▸ closed, ▾ open.
                    const float a = std::round(4.0f * s);
                    const ImVec2 c(x + a, rowr.GetCenter().y);
                    if (open) ldl->AddTriangleFilled(v2(c.x - a, c.y - a * 0.6f), v2(c.x + a, c.y - a * 0.6f), v2(c.x, c.y + a * 0.7f), L.secondary);
                    else ldl->AddTriangleFilled(v2(c.x - a * 0.6f, c.y - a), v2(c.x - a * 0.6f, c.y + a), v2(c.x + a * 0.7f, c.y), L.secondary);
                }
                x += std::round(18.0f * s);
                float right_end = rowr.Max.x - pad;
                if (cmdk) {
                    // Drawn over the row's fill; its target is the one above.
                    const ImVec2 back = ImGui::GetCursorScreenPos();
                    ImGui::PushID(r->key.c_str());
                    button_at(L, "##cmdk.source.draw", cmdk_r, kCommandLabel, true, false);
                    ImGui::PopID();
                    ImGui::SetCursorScreenPos(back);
                    right_end = cmdk_r.Min.x - std::round(6.0f * s);
                    if (cmdk_clicked) {
                        actions.select(r->key, {});
                        actions.open_file_prompt();
                    }
                }
                if (piece) {
                    const ImVec2 back = ImGui::GetCursorScreenPos();
                    const ImRect button(v2(actions_x, rowr.Min.y), rowr.Max);
                    ImGui::PushID(r->key.c_str());
                    if (caliper_ui::pressed(record("actions:" + r->key, button),
                            button_at(L, "##actions", button, "…", !commands.pending(), false, nullptr, "Piece actions"))) {
                        actions.select_piece(r->piece);
                        open_piece_menu = true;
                    }
                    ImGui::PopID();
                    ImGui::SetCursorScreenPos(back);
                    right_end = actions_x - pad;
                }
                const std::string shape = r->shape_text;
                const float shape_w = std::min(extent(L.mono, L.mono_size, shape).x, w * 0.55f);
                const float name_w = right_end - shape_w - std::round(10.0f * s) - x;
                const ImU32 ink = sel ? L.accent : L.text;
                put(ldl, L.ui, L.ui_size, v2(x, rowr.Min.y + (row - extent(L.ui, L.ui_size, "Ag").y) * 0.5f), ink,
                    fit(L.ui, L.ui_size, item.nested ? r->tag : r->name, name_w));
                const std::string sh = fit(L.mono, L.mono_size, shape, shape_w + 1.0f);
                put(ldl, L.mono, L.mono_size,
                     v2(right_end - extent(L.mono, L.mono_size, sh).x, rowr.Min.y + (row - extent(L.mono, L.mono_size, "Ag").y) * 0.5f),
                     L.faint, sh);
                if (open) {
                    for (const auto& c : r->shape.columns) {
                        const ImVec2 cp = ImGui::GetCursorScreenPos();
                        const ImRect cr(cp, v2(cp.x + w, cp.y + row));
                        const bool csel = pane.selected() == r->key && pane.selected_column() == c.name;
                        ImGui::PushID((r->key + "." + c.name).c_str());
                        ImGui::InvisibleButton("##col", cr.GetSize());
                        const bool ch = ImGui::IsItemHovered();
                        if (caliper_ui::pressed(record("column:" + r->key + "." + c.name, cr), ImGui::IsItemActivated()))
                            actions.select(r->key, c.name);
                        if (ImGui::IsItemActivated()) {
                            DragPayload payload;
                            payload.kind = DragPayload::Kind::column;
                            payload.source = r->key;
                            payload.column = c.name;
                            actions.press(std::move(payload), io.MousePos.x, io.MousePos.y);
                        }
                        if (ch && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) want_add = true;
                        ImGui::PopID();
                        if (csel) ldl->AddRectFilled(cr.Min, cr.Max, L.plate);
                        else if (ch) ldl->AddRectFilled(cr.Min, cr.Max, L.plate_hover);
                        if (csel) ldl->AddRectFilled(cr.Min, v2(cr.Min.x + 2.0f, cr.Max.y), L.accent);
                        const float cx = x + std::round(14.0f * s);
                        const float tw = extent(L.mono, L.mono_size, c.type).x;
                        put(ldl, L.mono, L.mono_size, v2(cx, cr.Min.y + (row - extent(L.mono, L.mono_size, "Ag").y) * 0.5f), csel ? L.accent : L.secondary,
                             fit(L.mono, L.mono_size, c.name, cr.Max.x - pad - tw - std::round(10.0f * s) - cx));
                        put(ldl, L.mono, L.mono_size, v2(cr.Max.x - pad - tw, cr.Min.y + (row - extent(L.mono, L.mono_size, "Ag").y) * 0.5f), L.faint, c.type);
                    }
                }
                // The inline prompt on this file, under its row.
                actions.widget_under("source:" + r->key, rowr.Min.x, w);
            }
            if (items.empty()) {
                const ImVec2 p = ImGui::GetCursorScreenPos();
                put(ldl, L.ui, L.ui_size, v2(p.x + pad, p.y + std::round(6.0f * s)), L.faint,
                     pane.filter().empty() ? "No sources" : "No match");
                ImGui::Dummy(v2(w, row));
            }
            // ⏎ with the list under the pointer adds the selection.
            if (ImGui::IsWindowHovered() && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Enter, false))
                want_add = true;
            if (want_add) actions.add(std::nullopt);
            if (!want_toggle.empty()) actions.toggle_expanded(want_toggle);
            if (want_more) actions.set_show_all_runs(!pane.show_all_runs());
        }
        ImGui::EndChild();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    if (open_piece_menu) ImGui::OpenPopup("Piece Actions");
    actions.draw_piece_actions();
}

// ---- Primitives ---------------------------------------------------------------------------

void BuilderPalette::draw_primitives(const BlueprintRect& rect) const {
    const BlueprintLook& L = look;
    const auto record = [&](const std::string& key, const ImRect& bounds) -> const std::string& {
        return items.put(key, sr(bounds));
    };
    const float s = L.text_scale;
    ImGui::SetCursorScreenPos(v2(rect.x, rect.y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, v2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, v2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, L.ground);
    if (ImGui::BeginChild("##builder.primitives", v2(rect.w, rect.h), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImRect head(v2(rect.x, rect.y), v2(rect.right(), rect.y + m.header));
        std::string sub;
        if (const PaneSource* r = pane.find_source(pane.selected()))
            sub = pane.selected_column().empty() ? r->name : r->name + "." + pane.selected_column();
        header_strip(L, dl, head, "Primitives", sub);
        const float pad = m.pad, row = m.row;
        float y = head.Max.y + std::round(pad * 0.5f);
        const ImGuiIO& io = ImGui::GetIO();
        std::optional<Primitive> want;   // added after the rows
        for (Primitive p : pane_primitives()) {
            if (y + row > rect.bottom() + 0.5f) break;
            const ImRect r(v2(rect.x, y), v2(rect.right(), y + row));
            const PanePlan& plan = actions.plan(p);
            const bool fits = !plan.refusal;
            ImGui::SetCursorScreenPos(r.Min);
            ImGui::PushID(blueprint::to_string(p));
            const bool clicked = ImGui::InvisibleButton("##prim", r.GetSize());
            const bool hovered = ImGui::IsItemHovered();
            if (ImGui::IsItemActivated()) {
                DragPayload payload;
                payload.kind = DragPayload::Kind::primitive;
                payload.primitive = p;
                actions.press(std::move(payload), io.MousePos.x, io.MousePos.y);
            }
            ImGui::PopID();
            const auto& name = record(std::string("primitive:") + blueprint::to_string(p), r);
            if (hovered && fits) dl->AddRectFilled(r.Min, r.Max, L.plate_hover);
            const std::string noun = pane_primitive_noun(p);
            put(dl, L.ui, L.ui_size, v2(r.Min.x + pad + std::round(18.0f * s), r.Min.y + (row - extent(L.ui, L.ui_size, "Ag").y) * 0.5f),
                 fits ? L.text : L.faint, noun);
            if (hovered && !fits && !plan.refusal.message.empty()) ImGui::SetTooltip("%s", plan.refusal.message.c_str());
            const bool tap = clicked && input.dragging().kind == DragPayload::Kind::none;
            const bool added = tap && input.tap(io.MousePos.x, io.MousePos.y, s);
            if (caliper_ui::pressed(name, added, fits)) want = p;
            y += row;
        }
        if (want) actions.add(*want);
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

}  // namespace caliper_host
