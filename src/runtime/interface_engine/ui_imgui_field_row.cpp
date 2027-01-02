// Lay out labeled fields and keep the last track input on the piece thread.
#include "runtime/interface_engine/ui_imgui_field_row.h"

#include "runtime/interface_engine/ui_imgui_internal.h"
#include "runtime/interface_engine/ui_text_regions.h"
#include "runtime/scene/label_layout.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <utility>

namespace caliper_ui {

namespace {

// The text of a column of a labeled row. The width of a column comes from the measure of its text, thus a quarter
// of a point of rounding does not cut it.
std::string fit_column(ImFont* font, float size, std::string_view text, float width) {
    return caliper_host::fit_with_ellipsis(text, width + 0.25f, [&](std::string_view part) {
        return font->CalcTextSizeA(size, FLT_MAX, 0.0f, part.data(), part.data() + part.size()).x;
    });
}

}  // namespace

void ImGuiFieldRow::begin(ImGuiUiBackend& ui, const UiLookColors& look, ImGuiFlow& flow,
                          std::string_view label, std::optional<std::string_view> value_text) {
    thread_.check();
    const bool has_value = value_text.has_value();
    const float total_w = consume_width();
    const Metrics m = metrics(
        total_w, has_value ? std::optional(ui.text_width(*value_text, true)) : std::nullopt, /*number=*/false, look);
    const ImVec2 origin = ImFloor(ImGui::GetCursorScreenPos());
    const float row_h = ImGui::GetFrameHeight();

    const std::string label_str(label);
    const char* raw = label_str.c_str();
    const char* label_end = ImGui::FindRenderedTextEnd(raw);
    const std::string_view vis_label(raw, static_cast<std::size_t>(label_end - raw));

    ImGui::PushID(label_str.empty() ? "##field_row" : raw);
    ImGui::BeginGroup();
    if (m.label_w > 0.0f)
        draw_column(ui, look, Column::Label, origin, m.label_w, row_h, vis_label);

    const float ctrl_x = origin.x + m.label_w + m.label_gap;
    ImGui::SetCursorScreenPos(ImVec2(ctrl_x, origin.y));
    ImGui::BeginGroup();
    ImGui::PushItemWidth(m.control_w);

    FieldRowState st;
    st.label = label_str;
    if (has_value)
        st.value_text.assign(value_text->data(), value_text->size());
    st.origin = origin;
    st.row_h = row_h;
    st.metrics = m;
    field_row_stack_.push_back(std::move(st));
    flow.enter_column();
}

void ImGuiFieldRow::end(ImGuiUiBackend& ui, const UiLookColors& look, ImGuiFlow& flow) {
    thread_.check();
    if (field_row_stack_.empty())
        return;

    const FieldRowState st = std::move(field_row_stack_.back());
    field_row_stack_.pop_back();
    flow.leave_scope();

    ImGui::PopItemWidth();
    if (ImGuiWindow* win = ImGui::GetCurrentWindow(); win && win->DC.IsSetPos) {
        ImGui::Dummy(ImVec2(st.metrics.control_w, st.row_h));
    }
    ImGui::EndGroup();
    const ImVec2 ctrl_max = ImGui::GetItemRectMax();

    if (st.metrics.has_value && st.metrics.value_w > 0.0f) {
        const float val_x =
            st.origin.x + st.metrics.label_w + st.metrics.label_gap + st.metrics.control_w + st.metrics.value_gap;
        draw_column(ui, look, Column::Value, ImVec2(val_x, st.origin.y), st.metrics.value_w, st.row_h, st.value_text);
    }

    ImGui::EndGroup();
    const float final_h = std::max(st.row_h, ctrl_max.y - st.origin.y);
    ui.record_rect_item(
        "field_row",
        st.label,
        st.origin,
        ImVec2(st.origin.x + st.metrics.total_w, st.origin.y + final_h));
    ImGui::PopID();
}

float ImGuiFieldRow::control_width(float fallback) const {
    thread_.check();
    return field_row_stack_.empty() ? fallback : field_row_stack_.back().metrics.control_w;
}

ImGuiFieldRow::Metrics ImGuiFieldRow::metrics(
    float total_w, std::optional<float> value_w, bool number, const UiLookColors& look) {
    Metrics m;
    const bool has_value = value_w.has_value();
    m.total_w = std::max(1.0f, total_w);
    m.has_value = has_value;
    const float s = (look.text_scale > 0.0f && std::isfinite(look.text_scale)) ? look.text_scale : 1.0f;
    const float base_gap = std::floor(std::max(4.0f, 8.0f * s));
    const float ref_label_w = std::floor(std::clamp(m.total_w * 0.28f, 72.0f * s, 160.0f * s));
    const float ref_value_w = std::floor(std::clamp(m.total_w * 0.22f, 76.0f * s, 116.0f * s));

    // Share the 3-column shrink threshold across sliders and field_row so stacked tracks
    // align on the same left edge even below 212 * text_scale.
    const float ref_gaps = 2.0f * base_gap;
    const float min_ctrl = std::floor(48.0f * s);
    m.label_w = ref_label_w;
    m.value_w = has_value ? ref_value_w : 0.0f;
    if (ref_label_w + ref_value_w + ref_gaps + min_ctrl > m.total_w) {
        const float budget = std::max(0.0f, m.total_w - ref_gaps - min_ctrl);
        const float sum = ref_label_w + ref_value_w;
        if (sum > 0.0f) {
            const float ratio = budget / sum;
            m.label_w = std::floor(ref_label_w * ratio);
            m.value_w = has_value ? std::floor(ref_value_w * ratio) : 0.0f;
        }
    }

    m.label_gap = (m.label_w > 0.0f) ? base_gap : 0.0f;
    if (const float need = std::ceil(value_w.value_or(0.0f)); need > m.value_w) {
        // The track gives the width that the value needs, down to its handle and 2 points on each side of it. The label
        // keeps its width, because the tracks of stacked rows start at one edge. A text of `ui.field_row` can have each
        // length, thus it takes no more than the normal column.
        const float room = m.total_w - m.label_w - m.label_gap - base_gap - ImGui::GetStyle().GrabMinSize - 4.0f;
        if (number) m.value_w = need <= room ? need : 0.0f;
        else m.value_w = std::max(m.value_w, std::min({need, ref_value_w, room}));
    }
    m.value_gap = (has_value && m.value_w > 0.0f) ? base_gap : 0.0f;
    const float used_gaps = m.label_gap + m.value_gap;
    m.control_w = std::max(1.0f, m.total_w - m.label_w - m.value_w - used_gaps);
    return m;
}

float ImGuiFieldRow::consume_width() const {
    thread_.check();
    const float avail_w = control_width(std::max(1.0f, ImGui::GetContentRegionAvail().x));
    if (ImGuiContext* g = ImGui::GetCurrentContext()) {
        if ((g->NextItemData.HasFlags & ImGuiNextItemDataFlags_HasWidth) != 0) {
            const float next_w = g->NextItemData.Width;
            g->NextItemData.HasFlags &= ~ImGuiNextItemDataFlags_HasWidth;
            if (next_w > 0.0f)
                return next_w;
            if (next_w < 0.0f)
                return std::max(1.0f, avail_w + next_w);
        }
    }
    return avail_w;
}

void ImGuiFieldRow::draw_column(ImGuiUiBackend& ui, const UiLookColors& look, Column column,
                                ImVec2 origin, float width, float row_h, std::string_view text) {
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy(ImVec2(std::max(0.0f, width), row_h));
    if (text.empty() || width <= 1.0f)
        return;

    const bool value = column == Column::Value;
    ImFont* font = value ? look.mono_font : look.ui_font;
    if (!font) font = ImGui::GetFont();
    const float size = value ? look.mono_size : look.ui_size;
    const float font_size = size > 0.0f ? size : ImGui::GetFontSize();
    const ImU32 text_col = value
        ? (look.text ? look.text : sternbild::col::parchment)
        : (look.secondary ? look.secondary : sternbild::col::secondary);

    const std::string shown = fit_column(font, font_size, text, width);
    const bool truncated = shown != text;
    if (!shown.empty()) {
        if (ImDrawList* dl = ImGui::GetWindowDrawList()) {
            const ImVec2 sz = font
                ? font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, shown.data(), shown.data() + shown.size())
                : ImGui::CalcTextSize(shown.data(), shown.data() + shown.size());
            const float tx = value ? origin.x + std::max(0.0f, std::floor(width - sz.x)) : origin.x;
            const float ty = origin.y + std::floor((row_h - sz.y) * 0.5f);
            dl->AddText(font, font_size, ImVec2(tx, ty), text_col, shown.data(), shown.data() + shown.size());
            if (ImGuiWindow* win = ImGui::GetCurrentWindow(); win && !win->SkipItems) {
                const auto [region_id, check_vert] = ui.text_regions_.window();
                ui.record_text_item(
                    shown,
                    tx,
                    ty,
                    tx + sz.x,
                    ty + sz.y,
                    dl->GetClipRectMin(),
                    dl->GetClipRectMax(),
                    region_id,
                    check_vert,
                    false);
            }
        }
    }
    if (truncated && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%.*s", static_cast<int>(text.size()), text.data());
    }
}

void ImGuiFieldRow::capture_item(bool released_after_edit) {
    thread_.check();
    last_field_item_ = {true, ImGui::IsItemHovered(), ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled),
                        released_after_edit || ImGui::IsItemDeactivatedAfterEdit()};
}

void ImGuiFieldRow::clear_item() {
    thread_.check();
    last_field_item_ = {};
}

bool ImGuiFieldRow::hovered(bool allow_disabled) const {
    thread_.check();
    const ImGuiHoveredFlags flags =
        allow_disabled ? ImGuiHoveredFlags_AllowWhenDisabled : ImGuiHoveredFlags_None;
    if (last_field_item_.valid) {
        const bool track_hov = allow_disabled
            ? last_field_item_.hovered_allow_disabled
            : last_field_item_.hovered;
        return track_hov || ImGui::IsItemHovered(flags);
    }
    return ImGui::IsItemHovered(flags);
}

bool ImGuiFieldRow::deactivated_after_edit() const {
    thread_.check();
    if (last_field_item_.valid)
        return last_field_item_.deactivated_after_edit;
    return ImGui::IsItemDeactivatedAfterEdit();
}

}  // namespace caliper_ui
