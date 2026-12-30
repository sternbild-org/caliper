// Only the host control can report a press of the approval button.
#include "runtime/interface_engine/ui_foreign_review_card.h"

#include "protocol/base/load_log.h"
#include "runtime/loading/load_frame.h"
#include "runtime/loading/view_loading.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace caliper_ui {

UiForeignReviewResult draw_ui_foreign_review_card(
    ImVec2 rect_min,
    ImVec2 rect_max,
    const UiForeignReviewInfo& info,
    const UiLookColors& look,
    const std::string& panel_id) {
    if (caliper_load::file) caliper_host::load_frame().error_card();
    const float w = rect_max.x - rect_min.x;
    const float h = rect_max.y - rect_min.y;
    if (w <= 1.0f || h <= 1.0f)
        return {};
    caliper_host::ViewLoading::note_panel_loading_surface();

    const ImU32 ground = look.ground ? look.ground : sternbild::col::ground;
    const ImU32 deep = look.deep ? look.deep : sternbild::col::deep;
    const ImU32 plate = look.plate ? look.plate : sternbild::col::plate;
    const ImU32 plate_hover = look.plate_hover ? look.plate_hover : sternbild::col::plate_hover;
    const ImU32 rule_faint = look.rule_faint ? look.rule_faint : sternbild::col::rule_faint;
    const ImU32 text_col = look.text ? look.text : sternbild::col::parchment;
    const ImU32 secondary = look.secondary ? look.secondary : sternbild::col::secondary;
    const ImU32 faint = look.faint ? look.faint : sternbild::col::faint;
    const ImU32 accent = look.accent ? look.accent : sternbild::col::bronze;

    const float ui_size = look.ui_size > 0.0f ? look.ui_size : 15.0f;
    const float small_size = look.small_size > 0.0f ? look.small_size : 13.0f;
    const float mono_size = look.mono_size > 0.0f ? look.mono_size : 13.0f;

    const float outer_inset = std::min(12.0f, std::min(w, h) * 0.06f);
    const float avail_w = std::max(16.0f, w - 2.0f * outer_inset);
    const float avail_h = std::max(16.0f, h - 2.0f * outer_inset);
    const float card_w = std::floor(std::min(avail_w, 680.0f));
    const float card_h = std::floor(info.source_preview.empty() ? std::min(avail_h, 240.0f) : avail_h);
    const float card_x = std::floor(rect_min.x + std::max(outer_inset, (w - card_w) * 0.5f));
    const float card_y = std::floor(rect_min.y + std::max(outer_inset, (h - card_h) * 0.5f));
    const ImVec2 card_min(card_x, card_y);
    const ImVec2 card_max(
        std::min(rect_max.x - 1.0f, card_x + card_w),
        std::min(rect_max.y - 1.0f, card_y + card_h));
    const float accent_h = 3.0f;

    UiForeignReviewResult result;

    ImGui::PushID(info.program_id.empty() ? "##foreign_review" : info.program_id.c_str());
    ImGui::SetCursorScreenPos(rect_min);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ground);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);

    if (ImGui::BeginChild(
            "##foreign_review_bg",
            ImVec2(w, h),
            ImGuiChildFlags_None,
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        if (ImDrawList* bg_dl = ImGui::GetWindowDrawList()) {
            bg_dl->AddRectFilled(card_min, card_max, plate);
            bg_dl->AddRectFilled(
                card_min,
                ImVec2(card_max.x, std::min(card_max.y, card_min.y + accent_h)),
                accent);
            bg_dl->AddRect(card_min, card_max, accent, 0.0f, 1.0f);
        }

        const ImVec2 body_pos(card_min.x, std::min(card_max.y, card_min.y + accent_h));
        const ImVec2 body_size(
            std::max(1.0f, card_max.x - card_min.x),
            std::max(1.0f, card_max.y - body_pos.y));
        ImGui::SetCursorScreenPos(body_pos);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 5.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);

        if (ImGui::BeginChild(
                "##foreign_review_body",
                body_size,
                ImGuiChildFlags_AlwaysUseWindowPadding,
                ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
                    ImGuiWindowFlags_NoScrollWithMouse)) {
            if (look.ui_font)
                ImGui::PushFont(look.ui_font, ui_size);
            ImGui::PushStyleColor(ImGuiCol_Text, accent);
            ImGui::TextUnformatted("Foreign piece requires review");
            ImGui::PopStyleColor();

            std::string title_line = info.program_id;
            if (!info.piece_pin.empty()) {
                if (!title_line.empty())
                    title_line += "  \xC2\xB7  ";
                title_line += info.piece_pin;
            }
            if (!info.piece_from.empty())
                title_line += " (" + info.piece_from + ")";
            if (!title_line.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, text_col);
                ImGui::TextUnformatted(title_line.data(), title_line.data() + title_line.size());
                ImGui::PopStyleColor();
            }
            if (look.ui_font)
                ImGui::PopFont();

            if (look.mono_font)
                ImGui::PushFont(look.mono_font, mono_size);
            ImGui::PushStyleColor(ImGuiCol_Text, secondary);

            const std::string origin_line =
                "from: " + (info.origin.empty() ? std::string("foreign blueprint") : info.origin);
            ImGui::TextUnformatted(origin_line.data(), origin_line.data() + origin_line.size());

            if (!info.piece_hash.empty()) {
                ImGui::TextUnformatted(
                    info.piece_hash.data(),
                    info.piece_hash.data() + info.piece_hash.size());
            }

            std::string limits_line = info.limits_summary;
            if (limits_line.empty()) {
                char lbuf[160];
                std::snprintf(
                    lbuf,
                    sizeof lbuf,
                    "frame_ms <= %.1f ms, memory <= %zu MiB",
                    info.frame_ms,
                    limits::kMemoryBytesMax >> 20);
                limits_line = lbuf;
            }
            ImGui::TextUnformatted(limits_line.data(), limits_line.data() + limits_line.size());

            ImGui::PopStyleColor();
            if (look.mono_font)
                ImGui::PopFont();

            ImGui::Spacing();

            const float footer_h = info.allow_approve
                ? (std::max(ui_size + 10.0f, ImGui::GetFrameHeight()) + 10.0f)
                : (small_size + 14.0f);

            if (!info.source_preview.empty()) {
                const float src_h = ImGui::GetContentRegionAvail().y - footer_h;
                if (src_h >= mono_size * 2.5f) {
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, deep);
                    ImGui::PushStyleColor(ImGuiCol_Border, rule_faint);
                    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
                    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
                    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));
                    if (ImGui::BeginChild(
                            "##foreign_piece_src",
                            ImVec2(-1.0f, src_h),
                            ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
                            ImGuiWindowFlags_HorizontalScrollbar)) {
                        if (look.mono_font)
                            ImGui::PushFont(look.mono_font, mono_size);
                        ImGui::PushStyleColor(ImGuiCol_Text, secondary);
                        ImGui::TextUnformatted(
                            info.source_preview.data(),
                            info.source_preview.data() + info.source_preview.size());
                        ImGui::PopStyleColor();
                        if (look.mono_font)
                            ImGui::PopFont();
                    }
                    ImGui::EndChild();
                    ImGui::PopStyleVar(3);
                    ImGui::PopStyleColor(2);
                    ImGui::Spacing();
                }
            }

            if (info.allow_approve) {
                ImGui::PushStyleColor(ImGuiCol_Button, plate);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, plate_hover);
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, accent);
                ImGui::PushStyleColor(ImGuiCol_Border, accent);
                ImGui::PushStyleColor(ImGuiCol_Text, text_col);
                if (look.ui_font)
                    ImGui::PushFont(look.ui_font, ui_size);
                if (pressed("foreign_approve:" + panel_id, ImGui::Button("Approve piece")) ||
                    pressed("foreign_approve:" + info.program_id, false) ||
                    pressed("ui:" + panel_id + ":Approve_piece", false))
                    result.approved = true;
                {
                    const ImVec2 bmin = ImGui::GetItemRectMin();
                    const ImVec2 bmax = ImGui::GetItemRectMax();
                    result.widgets.push_back(UiWidgetRect{
                        "button",
                        "Approve piece",
                        {bmin.x, bmin.y, bmax.x - bmin.x, bmax.y - bmin.y},
                    });
                }
                if (look.ui_font)
                    ImGui::PopFont();
                ImGui::PopStyleColor(5);
            } else {
                if (look.ui_font)
                    ImGui::PushFont(look.ui_font, small_size);
                ImGui::PushStyleColor(ImGuiCol_Text, faint);
                ImGui::TextWrapped("Approve this piece in Caliper App to run it.");
                ImGui::PopStyleColor();
                if (look.ui_font)
                    ImGui::PopFont();
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar(4);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(1);
    ImGui::PopID();

    return result;
}

}  // namespace caliper_ui
