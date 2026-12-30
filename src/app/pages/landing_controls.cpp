// Shared controls keep the same fonts, spacing and clipping in each view.
#include "app/pages/landing_controls.h"

#include "app/pages/landing_observations.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>

namespace landing_controls {
namespace {

namespace col = sternbild::col;
namespace metric = sternbild::metric;
namespace font_size = sternbild::font_size;
namespace tokens = sternbild::tokens;

std::string upper(std::string s) {
    for (char& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

// Headings track as the site's labels do (letter-spacing .16em, site/landing.css).
constexpr float kHeadingTracking = 0.16f;

}  // namespace

// std::string-backed InputText: the resize callback from imgui_stdlib.cpp,
// which is not compiled into the imgui target.
int grow_string(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* s = static_cast<std::string*>(data->UserData);
        s->resize(static_cast<size_t>(data->BufTextLen));
        data->Buf = s->data();
    }
    return 0;
}

bool any_popup_open() {
    return ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId |
                                           ImGuiPopupFlags_AnyPopupLevel);
}

std::string title_case_word(std::string s) {
    if (!s.empty()) s[0] = (char)std::toupper((unsigned char)s[0]);
    return s;
}

// Text in one face, size and colour at the cell cursor. The theme's cell
// padding already centres one 15 px line in the 22 px row, and the header
// labels sit at the same point, so cells and heads share a top line.
// Optionally flush right, so figures line up on their last digit.
void cell_text(const char* text, ImFont* face, float size, ImU32 colour,
               bool right_align) {
    ImGui::PushFont(face, size);   // null face keeps the current font
    if (right_align) {
        const float w = ImGui::CalcTextSize(text).x;
        const float avail = ImGui::GetContentRegionAvail().x;
        if (avail > w) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - w);
    }
    ImGui::PushStyleColor(ImGuiCol_Text, colour);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

// Same, wrapped at the cell or window edge (paths, reasons, prose).
void cell_wrapped(const char* text, ImFont* face, float size, ImU32 colour) {
    ImGui::PushFont(face, size);
    ImGui::PushStyleColor(ImGuiCol_Text, colour);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

// A faint single line: empty states and placeholders.
void faint_line(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, col::faint);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

// Distance from the line top to the baseline for a face at a size, so runs
// at different sizes on one row can share a baseline.
float ascent(ImFont* face, float size) {
    ImGui::PushFont(face, size);
    const float a = ImGui::GetFontBaked()->Ascent;
    ImGui::PopFont();
    return a;
}

void empty_row(const char* text) {
    ImGui::TableNextRow(ImGuiTableRowFlags_None, metric::row);
    ImGui::TableNextColumn();
    // The sentence runs across the row, not only the first column.
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float right = ImGui::GetCurrentTable() ? ImGui::GetCurrentTable()->WorkRect.Max.x : dl->GetClipRectMax().x;
    dl->PushClipRect(ImVec2(at.x, dl->GetClipRectMin().y), ImVec2(right, dl->GetClipRectMax().y), false);
    dl->AddText(at, col::faint, text);
    dl->PopClipRect();
    ImGui::Dummy(ImVec2(0.0f, ImGui::GetTextLineHeight()));
}

// The whole row takes clicks. A teal surface and left rule mark selection.
bool teal_row(const char* id, bool selected, bool* double_clicked) {
    const ImVec2 spacing = ImGui::GetStyle().ItemSpacing;
    const float pad_y = ImGui::GetStyle().CellPadding.y;
    ImGui::PushStyleColor(ImGuiCol_Header, col::selection_surface);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, selected ? col::selection_surface : col::plate_hover);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, selected ? col::selection_surface : col::plate_hover);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(spacing.x, 2.0f * pad_y));
    const bool pressed = ImGui::Selectable(
        id, selected,
        ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick |
            ImGuiSelectableFlags_AllowOverlap,
        ImVec2(0.0f, metric::row - 2.0f * pad_y));
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    if (double_clicked)
        *double_clicked = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    if (selected) {
        // The row spans the table's outer padding, which the first column's
        // clip rect leaves out: the bar gets a clip rect of its own, in the
        // rows' vertical clip.
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 mn = ImGui::GetItemRectMin();
        const ImVec2 mx = ImGui::GetItemRectMax();
        const float x = std::floor(mn.x);
        dl->PushClipRect(ImVec2(x, dl->GetClipRectMin().y), ImVec2(x + 2.0f, dl->GetClipRectMax().y), false);
        dl->AddRectFilled(ImVec2(x, std::floor(mn.y)), ImVec2(x + 2.0f, std::floor(mx.y)), col::selection_mark);
        dl->PopClipRect();
    }
    return pressed;
}

// The start screen's tables: sternbild::begin_table with the outer padding on,
// across the column's whole width (the column window's padding is the cell
// padding), so the rows' ground, the selection bar and the booktabs rules run
// edge to edge while the text keeps the inset of the headings above it. Ends
// with sternbild::end_table(), which pops the cell padding pushed here.
bool list_table(const char* id, int columns, ImVec2 size, ImGuiTableFlags extra) {
    const ImGuiTableFlags sizing = (extra & ImGuiTableFlags_SizingMask_) ? 0 : ImGuiTableFlags_SizingStretchProp;
    const ImGuiTableFlags flags =
        ImGuiTableFlags_ScrollY | ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_PadOuterX | sizing | extra;
    ImGui::SetCursorPosX(0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImGui::GetStyle().CellPadding);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32_BLACK_TRANS);
    ImGui::PushStyleColor(ImGuiCol_TableBorderStrong, IM_COL32_BLACK_TRANS);
    const bool open = ImGui::BeginTable(id, columns, flags, ImVec2(ImGui::GetWindowWidth(), size.y));
    ImGui::PopStyleColor(2);
    if (!open) ImGui::PopStyleVar();
    return open;
}

// A teal heading and optional subtitle sit above the section rule. The cursor
// goes below the rule unless the caller reserves room for a right-hand control.
void section_heading(const char* title, const char* subtitle, float right_w) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float line = metric::key_button;
    ImFont* ui = sternbild::fonts().ui;
    const float size = tokens::font::size::label;
    char upper_title[96];
    std::snprintf(upper_title, sizeof upper_title, "%s", upper(title).c_str());
    ImGui::PushFont(ui, size);
    const float text_h = ImGui::GetFontSize();
    ImGui::PopFont();
    const float ty = std::floor(at.y + (line - text_h) * 0.5f);
    const float tracking = kHeadingTracking * size;
    sternbild::text_tracked(dl, ui, size, ImVec2(std::floor(at.x), ty), col::selection_mark, upper_title, tracking);
    float x = at.x + sternbild::text_tracked_width(ui, size, upper_title, tracking);
    if (subtitle && *subtitle) {
        ImGui::PushFont(ui, font_size::ui_small);
        const float sh = ImGui::GetFontSize();
        dl->AddText(ImVec2(std::floor(x + metric::pad * 1.5f), std::floor(at.y + (line - sh) * 0.5f)), col::secondary,
                    subtitle);
        ImGui::PopFont();
    }
    const float rule_y = std::floor(at.y + line + tokens::space::s1);
    const ImVec2 win = ImGui::GetWindowPos();
    sternbild::rule_h(dl, std::floor(win.x), std::floor(win.x + ImGui::GetWindowWidth()), rule_y, col::rule);
    if (right_w > 0.0f) {
        ImGui::SetCursorScreenPos(ImVec2(at.x + width - right_w, at.y));
        return;
    }
    ImGui::SetCursorScreenPos(ImVec2(at.x, rule_y + 1.0f + metric::pad));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
}

// After a heading's right-end item: the cursor below the rule of the heading
// that section_heading() drew at `at`.
void heading_done(ImVec2 at) {
    const float rule_y = std::floor(at.y + metric::key_button + tokens::space::s1);
    ImGui::SetCursorScreenPos(ImVec2(at.x, rule_y + 1.0f + metric::pad));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
}

// Text cut with an ellipsis at `max_w` from the cursor, in one face and colour.
void clipped_text(const char* text, ImFont* face, float size, ImU32 colour, float max_w) {
    ImGui::PushFont(face, size);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetTextLineHeight();
    const float w = std::max(1.0f, max_w);
    ImGui::PushStyleColor(ImGuiCol_Text, colour);
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), at, ImVec2(at.x + w, at.y + h), at.x + w, text, nullptr,
                              nullptr);
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(std::min(w, ImGui::CalcTextSize(text).x), h));
    ImGui::PopFont();
}

void remember_item(LandingObservations& observations, const std::string& name) {
    if (!ImGui::IsItemVisible()) return;
    const ImDrawList* list = ImGui::GetWindowDrawList();
    const ImVec2 mn = ImMax(ImGui::GetItemRectMin(), list->GetClipRectMin());
    const ImVec2 mx = ImMin(ImGui::GetItemRectMax(), list->GetClipRectMax());
    if (mn.x >= mx.x || mn.y >= mx.y) return;
    observations.record(name, mn.x, mn.y, mx.x - mn.x, mx.y - mn.y);
}

// The last item's whole rectangle, clipped or not (buttons and rail rows).
void remember_rect(LandingObservations& observations, const std::string& name) {
    const ImVec2 mn = ImGui::GetItemRectMin();
    const ImVec2 mx = ImGui::GetItemRectMax();
    observations.record(name, mn.x, mn.y, mx.x - mn.x, mx.y - mn.y);
}

}  // namespace landing_controls
