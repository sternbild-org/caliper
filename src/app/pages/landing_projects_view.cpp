// The measured button width sets the next position of the heading.
#include "app/pages/landing_projects_view.h"

#include "app/pages/landing_filter.h"
#include "app/platform/shortcuts.h"
#include "app/pages/landing_controls.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace {

using namespace landing_controls;
namespace col = sternbild::col;
namespace font_size = sternbild::font_size;
namespace metric = sternbild::metric;
namespace tokens = sternbild::tokens;

using namespace caliper_host::shortcuts;
using caliper_host::split_filter_terms;

}  // namespace

// Home uses two columns when each has room for its controls. Project search
// uses the full width and the existing recent list.
void LandingProjectsView::draw(const Frame& frame, float x0, float y0, float x1, float y1) {
    const float inset = ImGui::GetStyle().CellPadding.x;
    const bool show_demo = frame.command.empty() && frame.featured;
    const bool show_run = frame.command.empty() && frame.has_run;
    const bool overview = show_demo || show_run;
    const float width = std::max(1.0f, x1 - x0 + 2.0f * inset);
    const float height = std::max(1.0f, y1 - y0);
    const bool columns = show_demo && width >= 46.0f * ImGui::GetFontSize() + metric::gap;
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(inset, 0.0f));
    ImGui::SetCursorScreenPos(ImVec2(x0 - inset, y0));
    if (columns) {
        const float demo_width = std::floor((width - metric::gap) * 0.5f);
        if (ImGui::BeginChild("##featured", ImVec2(demo_width, height), ImGuiChildFlags_AlwaysUseWindowPadding,
                              ImGuiWindowFlags_NoBackground)) {
            frame.draw_demo();
            frame.draw_questions();
        }
        ImGui::EndChild();
        ImGui::SameLine(0.0f, metric::gap);
        if (ImGui::BeginChild("##projects_overview", ImVec2(width - demo_width - metric::gap, height),
                              ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground)) {
            if (show_run) frame.draw_run();
            draw_recent(frame, true);
        }
        ImGui::EndChild();
    } else {
        if (ImGui::BeginChild(overview ? "##projects_overview" : "##projects", ImVec2(width, height),
                              ImGuiChildFlags_AlwaysUseWindowPadding, overview ? ImGuiWindowFlags_NoBackground : flags)) {
            if (show_demo) frame.draw_demo();
            if (show_run) frame.draw_run();
            if (show_demo) frame.draw_questions();
            if (!overview && frame.projects.rows().empty()) draw_no_projects(frame);
            else draw_recent(frame, overview);
        }
        ImGui::EndChild();
    }
    ImGui::PopStyleVar();
}

// The empty list (Xcode: "No Recent Projects"): one sentence, then New Project
// (the screen's one bronze button) and Open Project beside it, as the empty
// JetBrains Welcome screen offers New Project and Open, in the middle of the
// section.
void LandingProjectsView::draw_no_projects(const Frame& frame) {
    const char* sentence = "No recent projects.";
    ImGui::PushFont(sternbild::fonts().ui, font_size::ui);
    const ImVec2 text = ImGui::CalcTextSize(sentence);
    const ImVec2 button = sternbild::solid_button_size("New Project");
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float block_h = text.y + metric::gap + button.y;
    const float top = std::floor(origin.y + std::max(0.0f, (avail.y - block_h) * 0.5f));
    ImGui::SetCursorScreenPos(ImVec2(std::floor(origin.x + (avail.x - text.x) * 0.5f), top));
    ImGui::PushStyleColor(ImGuiCol_Text, col::secondary);
    ImGui::TextUnformatted(sentence);
    ImGui::PopStyleColor();
    remember_rect(frame.observations, "empty:sentence");
    const float pair_w = button.x + metric::pad + sternbild::key_button_width("Open Project");
    ImGui::SetCursorScreenPos(ImVec2(std::floor(origin.x + (avail.x - pair_w) * 0.5f), top + text.y + metric::gap));
    if (caliper_ui::pressed("empty:new-project", sternbild::solid_button("New Project"))) frame.form.request_new();
    remember_rect(frame.observations, "empty:new-project");
    ImGui::SameLine(0.0f, metric::pad);
    const bool can_open_project = frame.can_open;
    if (caliper_ui::pressed("empty:open-project", sternbild::key_button(kOpenProjectKey, "Open Project", can_open_project,
                              can_open_project ? nullptr : "projects are not available in this build"), can_open_project))
        frame.form.request_open();
    remember_rect(frame.observations, "empty:open-project");
    ImGui::PopFont();
}

// The recent projects, newest first (JetBrains Welcome list, Xcode's recent
// list): one two-line row per project, the folder's name on the first line and
// its full path, with the home folder written "~", in the muted colour and the
// smaller size on the second. The open project says "Open" at the right in
// the teal of state, selected or not, since a project stays open while the
// start screen shows; a folder that is gone is muted and says "Not found"
// there, and does not open. A click selects, a double click or Enter opens the project in its
// workspace (the open project's too). The row's menu has Open, Show in Finder
// and Remove from Recent Projects (JetBrains' Welcome row menu).
void LandingProjectsView::draw_recent(const Frame& frame, bool overview) {
    ImFont* ui = sternbild::fonts().ui;
    // The heading, with the section's three buttons at its right end, placed
    // by their width last frame (ImGui has no right-to-left flow). A search
    // says how many projects it shows of all.
    const ImVec2 heading_at = ImGui::GetCursorScreenPos();
    // The rows' text keeps the heading's left edge and the buttons' right edge.
    const float text_x0 = heading_at.x;
    const float text_x1 = heading_at.x + ImGui::GetContentRegionAvail().x;
    const std::string all = std::to_string(frame.projects.rows().size());
    const std::string count = split_filter_terms(frame.command).empty()
                                  ? (frame.projects.rows().size() == 1 ? std::string("1 project") : all + " projects")
                                  : std::to_string(frame.projects.shown().size()) + " of " + all +
                                        (frame.projects.rows().size() == 1 ? " project" : " projects");
    const char* open_refusal = frame.can_open ? nullptr : "projects are not available in this build";
    const char* attach_refusal = frame.can_attach ? nullptr : "live sessions are not available in this build";
    if (overview) {
        section_heading("Recent Projects", nullptr);
        auto action = [&](const char* label, const char* id, auto request, const char* shortcut,
                          const char* disabled_reason, bool first = false) {
            const float width = ImGui::CalcTextSize(label).x + 2.0f * ImGui::GetStyle().FramePadding.x;
            if (!first && ImGui::GetItemRectMax().x + metric::gap + width <= text_x1)
                ImGui::SameLine(0.0f, metric::gap);
            ImGui::BeginDisabled(disabled_reason != nullptr);
            if (caliper_ui::pressed(id, ImGui::Button(label))) {
                request();
                frame.navigation.clear_enter();
            }
            remember_item(frame.observations, id);
            ImGui::EndDisabled();
            sternbild::item_help(disabled_reason ? nullptr : shortcut, disabled_reason);
        };
        action("New Project", frame.projects.rows().empty() ? "empty:new-project" : "button:new-project",
               [&] { frame.form.request_new(); }, nullptr, nullptr, true);
        action("Open Project", frame.projects.rows().empty() ? "empty:open-project" : "button:open-project",
               [&] { frame.form.request_open(); }, kOpenProjectKey, open_refusal);
        action("Attach Session", "button:attach-session", [&] { frame.navigation.request_sessions(); },
               kAttachSessionKey, attach_refusal);
        ImGui::Spacing();
    } else {
        section_heading("Recent Projects", count.c_str(), std::max(1.0f, project_buttons_w_));
        const float bx0 = ImGui::GetCursorScreenPos().x;
        if (caliper_ui::pressed("button:new-project", sternbild::solid_button("New Project"))) frame.form.request_new();
        remember_rect(frame.observations, "button:new-project");
        ImGui::SameLine(0.0f, metric::pad);
        if (caliper_ui::pressed("button:open-project",
                sternbild::key_button(kOpenProjectKey, "Open Project", !open_refusal, open_refusal), !open_refusal))
            frame.form.request_open();
        remember_rect(frame.observations, "button:open-project");
        ImGui::SameLine(0.0f, metric::pad);
        if (caliper_ui::pressed("button:attach-session",
                sternbild::key_button(kAttachSessionKey, "Attach Session", !attach_refusal, attach_refusal), !attach_refusal))
            frame.navigation.request_sessions();
        remember_rect(frame.observations, "button:attach-session");
        project_buttons_w_ = ImGui::GetItemRectMax().x - bx0;
        heading_done(heading_at);
    }

    if (frame.projects.shown().empty()) {
        const std::string message = frame.projects.rows().empty() ? "No recent projects." : "No projects match \"" + frame.command + "\".";
        cell_wrapped(message.c_str(), ui, font_size::ui, col::secondary);
        if (frame.projects.rows().empty()) remember_item(frame.observations, "empty:sentence");
        return;
    }
    // A row: the name line and the path line with a space-s1 gap, and space-s2
    // above and below, so the row reads as one object.
    ImGui::PushFont(ui, font_size::ui);
    const float name_h = ImGui::GetFontSize();
    ImGui::PopFont();
    ImGui::PushFont(ui, font_size::ui_small);
    const float path_h = ImGui::GetFontSize();
    ImGui::PopFont();
    const float pad_y = tokens::space::s2;
    const float row_h = std::ceil(pad_y + name_h + tokens::space::s1 + path_h + pad_y);
    bool open = true;
    if (!overview) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f));
        ImGui::SetCursorPosX(0.0f);
        open = ImGui::BeginChild("##recent_rows", ImVec2(ImGui::GetWindowWidth(), std::max(row_h, ImGui::GetContentRegionAvail().y)),
                                 ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
        ImGui::PopStyleVar(2);
    }
    if (open) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        for (const size_t i : frame.projects.shown()) {
            const LandingRecentModel::Row& row = frame.projects.rows()[i];
            const bool selected = row.path == frame.projects.selected();
            ImGui::PushID(row.path.c_str());
            ImGui::PushStyleColor(ImGuiCol_Header, col::selection_surface);
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, selected ? col::selection_surface : col::plate_hover);
            ImGui::PushStyleColor(ImGuiCol_HeaderActive, selected ? col::selection_surface : col::plate_hover);
            if (caliper_ui::pressed("recent:" + row.name,
                    ImGui::Selectable("##recent", selected, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0.0f, row_h))))
                frame.projects.select(row.path);
            ImGui::PopStyleColor(3);
            const bool double_clicked = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
            remember_item(frame.observations, "recent:" + row.name);
            ImGui::SetItemTooltip("%s", row.path.c_str());
            const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
            // The list's child pushed its own padding; the menu takes the theme's.
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, sternbild::menu_padding());
            if (caliper_ui::pressed("recent-actions:" + row.name, false)) ImGui::OpenPopup("##recent_menu");
            const bool menu_open = ImGui::BeginPopupContextItem("##recent_menu");
            ImGui::PopStyleVar();
            if (menu_open) {
                frame.projects.select(row.path);
                const bool can_open = row.exists && frame.can_open;
                if (caliper_ui::ControlPress::item("menu:open", "Open",
                        [&](auto id) { return ImGui::MenuItem(id, nullptr, false, can_open); }, can_open))
                    frame.projects.open(row);
                remember_item(frame.observations, "menu:open");
                if (frame.can_reveal) {
                    if (caliper_ui::ControlPress::item("menu:show-in-finder", "Show in Finder",
                            [&](auto id) { return ImGui::MenuItem(id, nullptr, false, row.exists); }, row.exists)) frame.projects.request_reveal(row.path);
                    remember_item(frame.observations, "menu:show-in-finder");
                }
                ImGui::Separator();
                if (caliper_ui::ControlPress::item("menu:remove-recent", "Remove from Recent Projects",
                        [&](auto id) { return ImGui::MenuItem(id); })) frame.projects.request_remove(row.path);
                remember_item(frame.observations, "menu:remove-recent");
                sternbild::menu_end();
                ImGui::EndPopup();
            }
            if (double_clicked) frame.projects.open(row);
            if (selected && frame.navigation.scroll_requested()) ImGui::SetScrollHereY(0.5f);
            // The selected row's bar, as the other lists draw it.
            if (selected) dl->AddRectFilled(ImVec2(std::floor(mn.x), std::floor(mn.y)), ImVec2(std::floor(mn.x) + 2.0f, std::floor(mx.y)),
                                            col::selection_mark);
            // Right end: "Open" for the open project, "Not found" for one that is gone.
            float right = text_x1;
            if (row.open || !row.exists) {
                const char* word = row.open ? "Open" : "Not found";
                ImGui::PushFont(ui, font_size::ui_small);
                const ImVec2 ws = ImGui::CalcTextSize(word);
                right -= ws.x;
                dl->AddText(ImVec2(std::floor(right), std::floor(mn.y + (row_h - ws.y) * 0.5f)),
                            row.open ? col::parchment : col::secondary, word);
                ImGui::PopFont();
                right -= metric::gap;
            }
            // The two lines, cut with an ellipsis where the right end starts.
            const float x = text_x0;
            const float w = std::max(1.0f, right - x);
            ImGui::PushFont(ui, font_size::ui);
            ImGui::PushStyleColor(ImGuiCol_Text, row.exists ? col::parchment : col::secondary);
            const float ny = std::floor(mn.y + pad_y);
            ImGui::RenderTextEllipsis(dl, ImVec2(x, ny), ImVec2(x + w, ny + name_h), x + w, row.name.c_str(), nullptr, nullptr);
            ImGui::PopStyleColor();
            ImGui::PopFont();
            const std::string shown = LandingRecentModel::display_path(row.path);
            ImGui::PushFont(ui, font_size::ui_small);
            ImGui::PushStyleColor(ImGuiCol_Text, col::secondary);
            const float py = std::floor(ny + name_h + tokens::space::s1);
            ImGui::RenderTextEllipsis(dl, ImVec2(x, py), ImVec2(x + w, py + path_h), x + w, shown.c_str(), nullptr, nullptr);
            ImGui::PopStyleColor();
            ImGui::PopFont();
            ImGui::PopID();
        }
    }
    if (!overview) ImGui::EndChild();
    if (frame.navigation.section() == LandingNavigation::Section::projects) frame.navigation.clear_scroll();
}
