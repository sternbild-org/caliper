// Show the live session list and the actions available for its selected row.
#include "app/pages/landing_sessions_view.h"

#include "app/pages/landing_controls.h"
#include "runtime/live/live_attach.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <string>
#include <utility>

namespace {

using namespace landing_controls;
namespace col = sternbild::col;
namespace metric = sternbild::metric;
namespace font_size = sternbild::font_size;

}  // namespace

// Sessions (Attach Session): the live sessions of training scripts on this
// machine, read from their session files (<app data>/live), and
// the streams of caliper.serve() from their stream files (<app data>/streams/
// <pid>.json, state "stream", attached by their stream URL), relisted once a
// second, as a dense table like Instruments: script, pid, start
// time, state and the views it shows. The live core's listing rules apply: a
// killed script's row goes at the next listing, and an already-viewed one stays,
// marked, and cannot be attached. ↑↓ move, Enter or a double click attaches; under the table the
// Attach plate (disabled with the reason beside it when the row cannot
// attach) and the stream link field.
bool LandingSessionsView::attached(const caliper_live::SessionEntry& e) const {
    return live && !live->session.empty() && e.session == live->session;
}

void LandingSessionsView::draw_sessions(const LandingScreen::Context& ctx) const {
    if (!ctx.sessions || !ctx.attach) {
        section_heading("Sessions", nullptr);
        faint_line("Live sessions are not available in this build.");
        return;
    }
    caliper_live::SessionList& list = *ctx.sessions;
    list.refresh();
    const auto& rows = list.sessions();
    {
        char subtitle[64];
        const int n = (int)rows.size();
        std::snprintf(subtitle, sizeof subtitle, n == 1 ? "%d session" : "%d sessions", n);
        section_heading("Sessions", subtitle);
    }
    ImFont* ui = sternbild::fonts().ui;
    ImFont* mono = sternbild::fonts().mono;

    // Keep the same token across a reorder. Only the first choice is automatic.
    int sel = list.find(sessions_.selected());
    if (sessions_.needs_initial_selection()) {
        for (size_t i = 0; i < rows.size(); ++i) {
            if (caliper_live::can_attach(rows[i]) || attached(rows[i])) {
                sel = (int)i;
                break;
            }
        }
    }

    // The section's keys, claimed like the other lists' so ImGui's nav cursor
    // does not also act on them. While a field has the keys, they are its own.
    bool enter = false, row_opened = false;
    if (!any_popup_open() && !sessions_.input_active() && !editor_.active()) {
        const ImGuiID owner = ImGui::GetID("##session_keys");
        for (const ImGuiKey k : {ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_Enter, ImGuiKey_KeypadEnter})
            ImGui::SetKeyOwner(k, owner);
        int step = navigation_.step();
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true)) step += 1;
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true)) step -= 1;
        sel = sessions_.step(sel, step, (int)rows.size());
        enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
    }

    // The footer is the plate and a padding above and below it, as in the
    // Inspector (plus the stream link row when the host takes links); the
    // table takes the rest of the section.
    const float footer_h =
        kPlate + 2.0f * metric::pad + (ctx.attach_url ? kPlate + metric::gap : 0.0f);
    const float table_y = ImGui::GetCursorPosY();
    const float table_h =
        std::max(metric::row * 2.0f, ImGui::GetContentRegionAvail().y - footer_h);
    int drawn = -1;
    if (list_table("##sessions", 5, ImVec2(0.0f, table_h),
                               ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        static const std::string pid_heading = std::string(">") + caliper_live::kPidColumn;
        ImGui::TableSetupColumn(caliper_live::kScriptColumn, ImGuiTableColumnFlags_WidthFixed, 150.0f);
        ImGui::TableSetupColumn(pid_heading.c_str(), ImGuiTableColumnFlags_WidthFixed, 56.0f);
        ImGui::TableSetupColumn(caliper_live::kStartedColumn, ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(caliper_live::kStateColumn, ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn(caliper_live::kViewsColumn, ImGuiTableColumnFlags_WidthStretch);
        sternbild::table_header_row(/*top_rule=*/false);   // the heading's rule stands in for it

        for (int i = 0; i < (int)rows.size(); ++i) {
            const caliper_live::SessionEntry& e = rows[(size_t)i];
            const bool selected = i == sel;
            const bool here = attached(e);
            const bool can = here || caliper_live::can_attach(e);
            ImGui::PushID(e.session.c_str());
            ImGui::TableNextRow(ImGuiTableRowFlags_None, metric::row);

            ImGui::TableNextColumn();
            const float cell_x = ImGui::GetCursorPosX();
            bool double_clicked = false;
            // Select on press so the release draws the choice before a second click opens it.
            if (teal_row("##row", selected, &double_clicked) || ImGui::IsItemClicked()) sel = i;
            if (selected && ImGui::IsItemVisible()) drawn = i;
            remember_rect(observations_, "session-row:" + e.session);
            if (double_clicked && can) {
                sel = i;
                row_opened = true;
            }
            if (selected && sessions_.scroll_requested()) {
                const ImVec2 clip_min = ImGui::GetWindowDrawList()->GetClipRectMin();
                const ImVec2 clip_max = ImGui::GetWindowDrawList()->GetClipRectMax();
                if (ImGui::GetItemRectMin().y < clip_min.y ||
                    ImGui::GetItemRectMax().y > clip_max.y)
                    ImGui::SetScrollHereY(0.5f);
            }

            // Unavailable sessions still take selection. Keep their text legible on the teal surface.
            const ImU32 ink = can ? col::parchment : col::secondary;
            ImGui::SameLine();
            ImGui::SetCursorPosX(cell_x);
            cell_text(e.script.empty() ? e.session.c_str() : e.script.c_str(), ui, font_size::ui, ink);
            ImGui::TableNextColumn();
            cell_text(std::to_string(e.pid).c_str(), mono, font_size::mono, ink, true);
            ImGui::TableNextColumn();
            const std::string started = caliper_live::clock_time(e.start_unix_ms) + "  " +
                                        caliper_live::age_text(e.start_unix_ms);
            cell_text(started.c_str(), mono, font_size::mono, col::secondary);
            ImGui::TableNextColumn();
            cell_text(here ? "attached" : caliper_live::state_text(e).c_str(), ui, font_size::ui,
                      here && !selected ? col::live_mark : col::secondary);
            ImGui::TableNextColumn();
            cell_text(caliper_live::view_names(e).c_str(), mono, font_size::mono, col::secondary);
            ImGui::PopID();
        }
        if (rows.empty())
            empty_row(list.error().empty()
                          ? "No live sessions. A script opens one on its first "
                            "caliper.show() or caliper.serve(), and it is listed here while it runs."
                          : list.error().c_str());
        sternbild::end_table();
    }
    // The child window did not show a choice while the person used another section.
    const bool shown = sessions_.select(rows, sel, drawn) && !ImGui::IsWindowAppearing();

    // Footer: Attach, disabled with the reason beside it when the selected
    // row cannot attach.
    ImGui::SetCursorPosY(table_y + table_h + metric::pad);
    const caliper_live::SessionEntry* cur = sel >= 0 ? &rows[(size_t)sel] : nullptr;
    const bool cur_attached = cur && attached(*cur);
    const bool can = cur && (cur_attached || caliper_live::can_attach(*cur));
    const float button_y = ImGui::GetCursorPosY();
    const bool cancel_row = sessions_.cancel_row();
    const bool cancel_link = sessions_.cancel_link();
    ImGui::BeginDisabled(!(can && shown) && !cancel_row);
    const char* action = cancel_row ? "session:cancel" : "session:attach";
    const char* label = cancel_row ? "Cancel" : cur_attached ? "Live Page" : caliper_live::kAttachLabel;
    const bool pressed = caliper_ui::pressed(action, sternbild::primary_button(label, ImVec2(0.0f, kPlate), "Enter"));
    remember_rect(observations_, action);
    ImGui::EndDisabled();
    // Cancel still belongs to its button if the pending row leaves the list.
    bool cancel = cancel_row && (pressed || (enter && shown));
    if (!can && !cancel_row) {
        const char* reason = "no session to attach to";
        if (cur) {
            switch (caliper_live::session_state(*cur)) {
                case caliper_live::SessionState::Viewed:
                    reason = "another viewer is attached (one per session)";
                    break;
                case caliper_live::SessionState::Incompatible:
                    reason = "written by another Caliper version";
                    break;
                default:
                    break;
            }
        }
        // The plate gave its label's line to the row, so the reason sits on it.
        ImGui::SameLine(0.0f, metric::gap);
        ImGui::PushStyleColor(ImGuiCol_Text, col::faint);
        ImGui::TextUnformatted(reason);
        ImGui::PopStyleColor();
    }

    // A stream on this machine by its link (wire protocol v3), for a script
    // that streams with caliper.serve(): Enter in the field or Attach link.
    if (ctx.attach_url) {
        ImGui::SetCursorPosY(button_y + kPlate + metric::gap);
        ImGui::SetNextItemWidth(std::max(160.0f, ImGui::GetContentRegionAvail().x - 120.0f));
        std::string text = sessions_.input();
        const bool entered = caliper_ui::ControlPress::item("session:link", "##stream_link", [&](const char* id) {
            return ImGui::InputTextWithHint(id, "or a stream link: http://127.0.0.1:<port>/?token=...",
                                            text.data(), text.capacity() + 1,
                                            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackResize,
                                            grow_string, &text);
        });
        sessions_.edit(std::move(text), ImGui::IsItemActive());
        ImGui::SameLine(0.0f, metric::gap);
        ImGui::BeginDisabled(sessions_.input().empty() && !cancel_link);
        const bool clicked = caliper_ui::pressed(cancel_link ? "session:cancel" : "session:attach-link",
                                                 sternbild::word_button(cancel_link ? "Cancel" : "Attach link"));
        ImGui::EndDisabled();
        if (entered || clicked) {
            if (cancel_link) cancel = true;
            else sessions_.request_link();
        }
    }

    // A caliper.serve() stream's row attaches by its stream URL, as a pasted
    // link does; the token in it is never shown. The attached session's row
    // shows its page.
    if (cancel) {
        sessions_.cancel();
    } else if ((enter || pressed || row_opened) && can && shown) {
        sessions_.request_row(*cur, cur_attached, static_cast<bool>(ctx.attach_url), navigation_);
    }
}
