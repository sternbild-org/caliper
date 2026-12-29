// Keep the child order and link regions of nested areas on the piece thread.
#include "runtime/interface_engine/ui_imgui_area.h"

#include "runtime/interface_engine/ui_imgui_internal.h"
#include "runtime/interface_engine/ui_piece_body.h"
#include "runtime/ui/sternbild_theme.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace caliper_ui {

void ImGuiArea::apply_child_order(std::vector<AreaChildEntry>& entries) {
    if (entries.size() < 2)
        return;

    std::vector<AreaChildEntry> unique;
    unique.reserve(entries.size());
    for (const auto& e : entries) {
        if (!e.window)
            continue;
        bool replaced = false;
        for (auto& u : unique) {
            if (u.window == e.window) {
                u = e;
                replaced = true;
                break;
            }
        }
        if (!replaced)
            unique.push_back(e);
    }
    if (unique.size() < 2)
        return;

    std::vector<short> slots;
    slots.reserve(unique.size());
    for (const auto& e : unique)
        slots.push_back(e.window->BeginOrderWithinParent);
    std::sort(slots.begin(), slots.end());

    std::stable_sort(
        unique.begin(),
        unique.end(),
        [](const AreaChildEntry& a, const AreaChildEntry& b) {
            if (a.order != b.order)
                return a.order < b.order;
            return a.seq < b.seq;
        });

    for (std::size_t i = 0; i < unique.size(); ++i)
        unique[i].window->BeginOrderWithinParent = slots[i];
}

std::pair<ImRect, bool> ImGuiArea::begin(
    std::string_view id, float x, float y, float w, float h, const UiAreaOptions& opts,
    ImRect panel, ImGuiFlow& flow, UiPieceBody& body, UiTextRegions& regions) {
    thread_.check();
    const float pw = std::max(1.0f, panel.Max.x - panel.Min.x);
    const float ph = std::max(1.0f, panel.Max.y - panel.Min.y);
    const float fx = std::clamp(x, 0.0f, 1.0f);
    const float fy = std::clamp(y, 0.0f, 1.0f);
    const float fw = std::clamp(w, 0.0f, 1.0f - fx);
    const float fh = std::clamp(h, 0.0f, 1.0f - fy);

    float ax0 = std::floor(panel.Min.x + fx * pw);
    float ay0 = std::floor(panel.Min.y + fy * ph);
    const float ax1 = std::floor(panel.Min.x + (fx + fw) * pw);
    const float ay1 = std::floor(panel.Min.y + (fy + fh) * ph);
    const float aw = std::max(1.0f, ax1 - ax0);
    const float ah = std::max(1.0f, ay1 - ay0);
    if (ax0 + aw > panel.Max.x)
        ax0 = std::max(panel.Min.x, panel.Max.x - aw);
    if (ay0 + ah > panel.Max.y)
        ay0 = std::max(panel.Min.y, panel.Max.y - ah);

    const ImVec2 area_min(ax0, ay0);
    const ImVec2 area_max(ax0 + aw, ay0 + ah);

    AreaScope scope;
    scope.parent_window = ImGui::GetCurrentWindow();
    if (scope.parent_window) {
        scope.saved_cursor_pos = scope.parent_window->DC.CursorPos;
        scope.saved_cursor_pos_prev_line = scope.parent_window->DC.CursorPosPrevLine;
        scope.saved_cursor_max_pos = scope.parent_window->DC.CursorMaxPos;
        scope.saved_ideal_max_pos = scope.parent_window->DC.IdealMaxPos;
        scope.saved_prev_line_size = scope.parent_window->DC.PrevLineSize;
        scope.saved_curr_line_size = scope.parent_window->DC.CurrLineSize;
        scope.saved_is_same_line = scope.parent_window->DC.IsSameLine;
        scope.saved_is_set_pos = scope.parent_window->DC.IsSetPos;
    }
    scope.saved_panel_min = panel.Min;
    scope.saved_panel_max = panel.Max;
    scope.saved_flow = flow.enter_area();
    scope.area_min = area_min;
    scope.area_max = area_max;
    scope.order = opts.order;
    scope.seq = next_area_seq_++;
    scope.border = opts.border;
    scope.scroll = opts.scroll;

    const float pad = std::max(0.0f, opts.padding);
    const std::string id_label(id);
    const std::string child_id = id.empty() ? std::string("##area") : ("##area_" + id_label);

    ImGui::SetCursorScreenPos(area_min);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);

    const ImGuiChildFlags child_flags =
        pad > 0.0f ? ImGuiChildFlags_AlwaysUseWindowPadding : ImGuiChildFlags_None;
    ImGuiWindowFlags win_flags = ImGuiWindowFlags_NoBackground;
    if (!opts.scroll)
        win_flags |= ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (!opts.interactive)
        win_flags |= ImGuiWindowFlags_NoInputs;

    body.pause();
    const bool vis = ImGui::BeginChild(child_id.c_str(), ImVec2(aw, ah), child_flags, win_flags);
    body.resume();
    ImGui::PopStyleVar(3);

    scope.child_window = ImGui::GetCurrentWindow();
    scope.visible = vis;
    if (vis && opts.bg.has_value()) {
        if (ImDrawList* dl = ImGui::GetWindowDrawList()) {
            dl->AddRectFilled(area_min, area_max, static_cast<ImU32>(*opts.bg));
        }
    }

    regions.enter_window(opts.scroll);

    const ImRect clipped = scope.child_window->ClipRect;
    auto stack_order = area_stack_.empty() ? decltype(UiAreaLinkRegion::stack_order){}
                                          : area_links_[area_stack_.back().seq].stack_order;
    stack_order.emplace_back(scope.order, scope.seq);
    area_links_.push_back({std::to_string(scope.child_window->ID),
        {clipped.Min.x, clipped.Min.y, clipped.Max.x, clipped.Max.y}, false,
        {}, std::string(id), std::move(stack_order)});
    area_stack_.push_back(std::move(scope));
    return {ImRect(area_min, area_max), vis};
}

void ImGuiArea::link_write() {
    thread_.check();
    if (!area_stack_.empty()) area_links_[area_stack_.back().seq].writes_links = true;
}

void ImGuiArea::link_read(UiLinkReadKind kind, std::string_view id) {
    thread_.check();
    if (!area_stack_.empty()) area_links_[area_stack_.back().seq].reads.emplace(kind, id);
}

std::optional<ImRect> ImGuiArea::end(
    const UiLookColors& look, ImGuiFlow& flow, UiPieceBody& body, UiTextRegions& regions) {
    thread_.check();
    if (area_stack_.empty())
        return std::nullopt;

    AreaScope scope = std::move(area_stack_.back());
    area_stack_.pop_back();

    if (scope.visible && scope.border) {
        if (ImDrawList* dl = ImGui::GetWindowDrawList()) {
            const ImU32 border_col = look.rule ? look.rule : sternbild::col::rule;
            dl->AddRect(scope.area_min, scope.area_max, border_col, 0.0f, ImDrawFlags_None, 1.0f);
        }
    }

    if (ImGuiWindow* win = ImGui::GetCurrentWindow(); win && win->DC.IsSetPos) {
        ImGui::SetCursorScreenPos(scope.area_min);
        ImGui::Dummy(ImVec2(0.0f, 0.0f));
    }

    body.pause();
    ImGui::EndChild();
    body.resume();

    if (ImGuiWindow* parent = ImGui::GetCurrentWindow(); parent && parent == scope.parent_window) {
        parent->DC.CursorPos = scope.saved_cursor_pos;
        parent->DC.CursorPosPrevLine = scope.saved_cursor_pos_prev_line;
        parent->DC.CursorMaxPos = scope.saved_cursor_max_pos;
        parent->DC.IdealMaxPos = scope.saved_ideal_max_pos;
        parent->DC.PrevLineSize = scope.saved_prev_line_size;
        parent->DC.CurrLineSize = scope.saved_curr_line_size;
        parent->DC.IsSameLine = scope.saved_is_same_line;
        parent->DC.IsSetPos = scope.saved_is_set_pos;
    }

    flow.leave_area(std::move(scope.saved_flow));
    regions.leave_window(scope.scroll);

    if (scope.parent_window && scope.child_window) {
        const AreaChildEntry entry{scope.child_window, scope.order, scope.seq};
        bool appended = false;
        for (auto& bucket : area_children_by_parent_) {
            if (bucket.first == scope.parent_window) {
                bucket.second.push_back(entry);
                appended = true;
                break;
            }
        }
        if (!appended) {
            area_children_by_parent_.push_back({scope.parent_window, {entry}});
        }
    }
    return ImRect(scope.saved_panel_min, scope.saved_panel_max);
}

std::vector<UiAreaLinkRegion> ImGuiArea::finish() {
    thread_.check();
    for (auto& bucket : area_children_by_parent_)
        apply_child_order(bucket.second);
    return std::move(area_links_);
}

}  // namespace caliper_ui
