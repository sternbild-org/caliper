// Manage nested tables on the piece thread. The backend supplies the header font.
#include "runtime/interface_engine/ui_imgui_table.h"

#include "runtime/interface_engine/ui_imgui_internal.h"
#include "runtime/interface_engine/ui_piece_body.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <string>

namespace caliper_ui {

namespace {

// The plain table pushes two border colors, one header color and two row colors.
constexpr int style_color_count = 5;

}  // namespace

bool ImGuiTables::begin(std::string_view id, int cols, const UiTableOptions& opts, const UiLookColors& look,
                       ImGuiFlow& flow, UiPieceBody& body, UiTextRegions& regions) {
    thread_.check();
    if (cols <= 0 || cols >= IMGUI_TABLE_MAX_COLUMNS)
        return false;

    const std::string id_str = id.empty() ? std::string("##table") : std::string(id);
    const ImVec2 outer_size(
        opts.width > 0.0f ? opts.width : 0.0f,
        opts.height > 0.0f ? opts.height : 0.0f);

    bool open = false;
    bool pushed_style = false;
    // A scrolling table opens its own child window inside BeginTable.
    const bool table_scroll_y = opts.booktabs || opts.scroll_y || opts.height > 0.0f;
    if (table_scroll_y) body.pause();
    if (opts.booktabs) {
        ImGuiTableFlags flags = opts.fixed_fit ? ImGuiTableFlags_SizingFixedFit : ImGuiTableFlags_None;
        if (opts.resizable)
            flags |= ImGuiTableFlags_Resizable;
        open = sternbild::begin_table(id_str.c_str(), cols, outer_size, flags);
    } else {
        ImGuiTableFlags flags =
            (opts.fixed_fit ? ImGuiTableFlags_SizingFixedFit : ImGuiTableFlags_SizingStretchProp) |
            ImGuiTableFlags_NoPadOuterX |
            ImGuiTableFlags_BordersInnerH |
            ImGuiTableFlags_BordersOuterH;
        if (opts.borders)
            flags |= ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_BordersOuterV;
        if (opts.row_bg)
            flags |= ImGuiTableFlags_RowBg;
        if (opts.resizable)
            flags |= ImGuiTableFlags_Resizable;
        if (table_scroll_y)
            flags |= ImGuiTableFlags_ScrollY;

        const ImU32 plate = look.plate ? look.plate : sternbild::col::plate;
        const ImU32 rule = look.rule ? look.rule : sternbild::col::rule;
        const ImU32 rule_faint = look.rule_faint ? look.rule_faint : sternbild::col::rule_faint;

        ImGui::PushStyleColor(ImGuiCol_TableBorderStrong, rule);
        ImGui::PushStyleColor(ImGuiCol_TableBorderLight, rule_faint);
        ImGui::PushStyleColor(ImGuiCol_TableHeaderBg, plate);
        ImGui::PushStyleColor(ImGuiCol_TableRowBg, IM_COL32_BLACK_TRANS);
        ImGui::PushStyleColor(
            ImGuiCol_TableRowBgAlt,
            opts.row_bg ? sternbild::with_alpha(plate, 128) : IM_COL32_BLACK_TRANS);

        open = ImGui::BeginTable(id_str.c_str(), cols, flags, outer_size);
        if (!open) ImGui::PopStyleColor(style_color_count);
        pushed_style = open;
    }

    if (table_scroll_y) body.resume();
    if (!open) return false;
    stack_.push_back(TableScope{pushed_style, opts.booktabs, table_scroll_y, opts.row_height, cols});
    if (table_scroll_y)
        regions.enter_scroll_table();
    flow.enter_column();
    return true;
}

void ImGuiTables::setup_column(std::string_view label, float width) {
    thread_.check();
    if (stack_.empty())
        return;
    const std::string label_str(label);
    if (width > 0.0f) {
        ImGui::TableSetupColumn(label_str.c_str(), ImGuiTableColumnFlags_WidthFixed, width);
    } else {
        // Only the first layout needs a finite seed. Later layouts derive
        // stretch weights from the measured content.
        const float weight = ImGui::GetCurrentTable()->IsInitializing ? 1.0f : 0.0f;
        ImGui::TableSetupColumn(label_str.c_str(), ImGuiTableColumnFlags_WidthStretch, weight);
    }
}

void ImGuiTables::headers_row(ImFont* table_font) {
    thread_.check();
    if (stack_.empty())
        return;
    if (stack_.back().booktabs) {
        ImGui::TableSetupScrollFreeze(0, 1);
        sternbild::table_header_row(true, table_font);
    } else {
        ImGui::TableHeadersRow();
    }
}

void ImGuiTables::swatches(
    const std::vector<UiTableHeaderSwatch>& swatches, const UiLookColors& look, ImFont* table_font) {
    thread_.check();
    if (stack_.empty() || swatches.empty())
        return;
    ImGuiTable* table = ImGui::GetCurrentTable();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (!table || !dl)
        return;
    const float scale = (look.text_scale > 0.0f) ? look.text_scale : 1.0f;
    const float sw = std::round(7.0f * scale);
    const float size = sternbild::font_size::ui_small;
    ImFont* font = table_font ? table_font : sternbild::fonts().ui;
    if (!font) font = look.ui_font ? look.ui_font : ImGui::GetFont();
    for (const UiTableHeaderSwatch& s : swatches) {
        if (s.col_0based < 0 || s.col_0based >= table->ColumnsCount)
            continue;
        const ImGuiTableColumn& tc = table->Columns[s.col_0based];
        const char* raw_name = ImGui::TableGetColumnName(s.col_0based);
        if (!raw_name)
            continue;
        if (raw_name[0] == '>')
            ++raw_name;
        std::string upper(raw_name);
        for (char& ch : upper)
            ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        const float lw = sternbild::text_tracked_width(font, size, upper.c_str(), sternbild::metric::tracking * size);
        const float cy = std::round((table->RowPosY1 + table->RowPosY2) * 0.5f);
        const float x = s.right_aligned ? (tc.WorkMaxX - lw - sw - 6.0f) : (tc.WorkMinX + lw + 6.0f);
        dl->AddRectFilled(ImVec2(x, cy - sw * 0.5f), ImVec2(x + sw, cy + sw * 0.5f), static_cast<ImU32>(s.color));
    }
}

void ImGuiTables::source_rows(const UiTableSourceRows& rows, const UiLookColors& look) {
    thread_.check();
    if (stack_.empty() || !rows.source.table_rows || !rows.source.table_rows->is_array())
        return;
    const nlohmann::json& arr = *rows.source.table_rows;
    const int nrows = static_cast<int>(arr.size());
    if (nrows <= 0)
        return;
    const int ncols = stack_.back().ncols;
    if (ncols <= 0)
        return;
    const float rh = rows.row_height > 0.0f
        ? rows.row_height
        : (stack_.back().row_height > 0.0f ? stack_.back().row_height
                                           : sternbild::metric::row);
    const bool pushed_font = (look.mono_font != nullptr);
    if (pushed_font) {
        const float msz = look.mono_size > 0.0f ? look.mono_size : ImGui::GetFontSize();
        ImGui::PushFont(look.mono_font, msz);
    }
    ImGuiListClipper clip;
    clip.Begin(nrows, rh);
    while (clip.Step()) {
        for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r) {
            ImGui::TableNextRow(ImGuiTableRowFlags_None, rh);
            const nlohmann::json& row = arr[static_cast<std::size_t>(r)];
            if (!row.is_array())
                continue;
            for (int c = 0; c < ncols; ++c) {
                ImGui::TableNextColumn();
                if (static_cast<std::size_t>(c) >= row.size())
                    continue;
                const nlohmann::json& cell = row[static_cast<std::size_t>(c)];
                std::string text;
                const char* cstr = nullptr;
                if (cell.is_string()) {
                    cstr = cell.get_ref<const std::string&>().c_str();
                } else if (!cell.is_null()) {
                    text = cell.dump();
                    cstr = text.c_str();
                } else {
                    cstr = "";
                }
                const bool is_num =
                    static_cast<std::size_t>(c) < rows.numeric.size() && rows.numeric[static_cast<std::size_t>(c)];
                if (is_num) {
                    const float w = ImGui::CalcTextSize(cstr).x;
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - w));
                }
                ImGui::TextUnformatted(cstr);
            }
        }
    }
    if (pushed_font)
        ImGui::PopFont();
}

void ImGuiTables::next_row() {
    thread_.check();
    if (stack_.empty())
        return;
    const float rh = (stack_.back().row_height > 0.0f)
        ? stack_.back().row_height
        : 0.0f;
    ImGui::TableNextRow(ImGuiTableRowFlags_None, rh);
}

bool ImGuiTables::next_column() {
    thread_.check();
    if (stack_.empty())
        return false;
    return ImGui::TableNextColumn();
}

void ImGuiTables::end(ImGuiFlow& flow, UiPieceBody& body, UiTextRegions& regions) {
    thread_.check();
    if (stack_.empty())
        return;
    const TableScope scope = stack_.back();
    stack_.pop_back();
    if (scope.scroll_y) body.pause();
    if (scope.booktabs) {
        sternbild::end_table();
    } else {
        ImGui::EndTable();
        if (scope.pushed_style)
            ImGui::PopStyleColor(style_color_count);
    }
    if (scope.scroll_y) body.resume();
    if (scope.scroll_y)
        regions.leave_scroll_table();
    flow.leave_scope();
}

bool ImGuiTables::open() const {
    thread_.check();
    return !stack_.empty();
}

}  // namespace caliper_ui
