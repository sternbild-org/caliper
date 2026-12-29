// Draw the location dialog inside the modal and the workspace chooser after it.
#include "app/pages/landing_project_form_view.h"

#include "app/pages/landing_controls.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_theme.h"

#include <ImGuiFileDialog.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>

namespace {

using namespace landing_controls;
namespace col = sternbild::col;
namespace metric = sternbild::metric;
namespace tokens = sternbild::tokens;

constexpr float kFormField = 360.0f;   // New Project's fields

}  // namespace

std::optional<std::string> LandingProjectFormView::draw() const {
    draw_new_project();
    return draw_folder_dialog(FolderFor::open_project);
}

// New Project (JetBrains New Project: a name and a location, with a button
// beside the location that opens the folder chooser): a small form with Name
// and Location, where Browse asks for the location's folder.
// Create makes <Location>/<Name> through Context::new_project, which opens it
// as the workspace and adds it to the list; a refusal stays in the form. Enter
// creates and Esc cancels, as in the other forms of the app.
void LandingProjectFormView::draw_new_project() const {
    const char* title = "New Project";
    if (form.begin_new()) ImGui::OpenPopup(title);
    const ImVec2 centre((content_rect[0] + content_rect[2]) * 0.5f, (content_rect[1] + content_rect[3]) * 0.5f);
    ImGui::SetNextWindowPos(centre, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        return;
    remember_rect(observations, "new-project");
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    sternbild::label("Name");
    ImGui::SetNextItemWidth(kFormField);
    form.edit_name();
    remember_rect(observations, "new-project:name");
    ImGui::Dummy(ImVec2(0.0f, tokens::space::s1));
    sternbild::label("Location");
    const float browse_x = ImGui::GetCursorPosX() + kFormField;
    ImGui::SetNextItemWidth(kFormField);
    form.edit_location();
    remember_rect(observations, "new-project:location");
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::SetCursorPosX(browse_x + metric::pad);
    if (caliper_ui::pressed("new-project:browse",
            sternbild::key_button("", "Browse"), !form.waiting()) && !form.waiting()) {
        std::error_code ec;
        form.request_folder(ctx.choose_folder, FolderFor::location,
                       std::filesystem::is_directory(form.location(), ec) ? form.location() : dialog_start());
    }
    remember_rect(observations, "new-project:browse");
    // Enter and Esc belong to the folder request while it waits, also on the
    // frame it ends.
    const bool dialog = form.waiting();
    draw_folder_dialog(FolderFor::location);
    if (!form.error().empty()) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + kFormField);
        ImGui::PushStyleColor(ImGuiCol_Text, col::warning);
        ImGui::TextWrapped("%s", form.error().c_str());
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
    }
    ImGui::Dummy(ImVec2(0.0f, metric::pad));
    const bool ready = !form.name().empty() && !form.location().empty() && ctx.new_project;
    ImGui::BeginDisabled(!ready);
    const bool create = caliper_ui::pressed("new-project:create",
            sternbild::primary_button("Create", ImVec2(0, 0), dialog ? nullptr : "Enter")) ||
                        (!dialog && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                                     ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)));
    remember_rect(observations, "new-project:create");
    ImGui::EndDisabled();
    ImGui::SameLine(0.0f, metric::gap);
    const bool cancel = caliper_ui::pressed("new-project:cancel",
            sternbild::key_button("Esc", "Cancel")) || (!dialog && ImGui::IsKeyPressed(ImGuiKey_Escape, false));
    remember_rect(observations, "new-project:cancel");
    bool done = cancel;
    if (!cancel && create && ready) {
        std::string why;
        done = ctx.new_project(form.name(), form.location(), &why);
        if (!done) form.refuse(why);
    }
    if (done) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

std::optional<std::string> LandingProjectFormView::draw_folder_dialog(FolderFor what) const {
    if (!form.shows_dialog(what)) return std::nullopt;
    ImGuiFileDialog* dialog = ImGuiFileDialog::Instance();
    const char* key = what == FolderFor::open_project ? "open_project" : "location";
    const ImVec2 at(content_rect[0], content_rect[1]);
    const ImVec2 size(std::max(1.0f, content_rect[2] - content_rect[0]), std::max(1.0f, content_rect[3] - content_rect[1]));
    ImGui::SetNextWindowPos(at);
    ImGui::SetNextWindowSize(size);
    std::string chosen;
    bool closed = false;
    // The dialog has no selection rule. Use teal for selection and a neutral fill for hover.
    // Both opaque blends keep the fill visible on ground and the text legible on top.
    const ImU32 selection = ImAlphaBlendColors(col::ground, sternbild::with_alpha(col::selection_mark, 153));
    const ImU32 hover = ImAlphaBlendColors(col::ground, sternbild::with_alpha(col::faint, 172));
    ImGui::PushStyleColor(ImGuiCol_Header, selection);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, hover);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, selection);
    // Tiles and Content use the disabled text color for selectable folder details.
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, col::parchment);
    const bool answered = dialog->display(key, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                 ImGuiWindowFlags_NoSavedSettings,
                        size, size);
    ImGui::PopStyleColor(4);
    if (answered) {
        if (dialog->isOk()) chosen = dialog->getCurrentPath();
        closed = true;
    }
    if (!closed && dialog->isOpened(key)) {
        observations.record("folder-dialog", at.x, at.y, size.x, size.y);
        // The driver's `landing choose`, as OK; Esc, as Cancel, while no field
        // of the dialog has the keys.
        if (!form.chosen_folder().empty()) {
            chosen = form.chosen_folder();
            closed = true;
        } else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::GetIO().WantTextInput) {
            closed = true;
        }
    }
    if (!closed) return std::nullopt;
    dialog->close();
    return form.finish_dialog(what, chosen);
}
