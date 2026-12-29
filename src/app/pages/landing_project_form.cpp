#include "app/pages/landing_project_form.h"

#include "app/pages/recent_workspaces.h"
#include "runtime/ui/control_press.h"

#include <ImGuiFileDialog.h>
#include <imgui.h>

#include <cstddef>
#include <utility>

bool LandingProjectForm::begin_new() {
    if (!new_project_open_) return false;
    new_project_open_ = false;
    new_name_.clear();
    new_location_.clear();
    new_error_.clear();
    return true;
}

bool LandingProjectForm::take_open() {
    return std::exchange(open_dialog_, false);
}

void LandingProjectForm::refuse(const std::string& why) {
    new_error_ = why.empty() ? std::string("The project was not made.") : why;
}

void LandingProjectForm::edit_name() {
    edit("new-project:name", "##name", new_name_);
}

void LandingProjectForm::edit_location() {
    edit("new-project:location", "##location", new_location_);
}

void LandingProjectForm::edit(const char* key, const char* label, std::string& text) {
    auto resize = [](ImGuiInputTextCallbackData* data) {
        if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
            auto& field = *static_cast<std::string*>(data->UserData);
            field.resize(static_cast<size_t>(data->BufTextLen));
            data->Buf = field.data();
        }
        return 0;
    };
    if (caliper_ui::ControlPress::item(key, label, [&](auto id) {
            return ImGui::InputText(id, text.data(), text.capacity() + 1,
                                    ImGuiInputTextFlags_CallbackResize, resize, &text);
        }))
        new_error_.clear();
}

bool LandingProjectForm::choose_folder(const std::string& folder) {
    if (folder_for_ == FolderFor::none || folder.empty()) return false;
    chosen_folder_ = folder;
    return true;
}

// A folder for Open Project or New Project's location. On macOS the platform's
// chooser (folder_picker.h), an NSOpenPanel sheet as VS Code and Xcode use, or
// in a hidden app a request that the driver answers; elsewhere the in-app
// dialog. The answer arrives between frames, and take_folder_answer() takes it.
void LandingProjectForm::request_folder(const caliper_host::FolderChooser& choose, FolderFor what, const std::string& start) {
    if (folder_for_ != FolderFor::none) return;
    if (!choose) {
        open_folder_dialog(what, start);
        return;
    }
    folder_for_ = what;
    native_request_ = true;
    chosen_folder_.clear();
    folder_answer_ = std::make_shared<FolderAnswer>();
    caliper_host::FolderRequest request;
    request.prompt = what == FolderFor::open_project ? "Open" : "Choose";
    request.start = start;
    // VS Code's folder chooser offers New Folder for Open Folder too.
    request.can_create = true;
    std::weak_ptr<FolderAnswer> answer = folder_answer_;
    choose(request, [answer](const std::string& folder) {
        if (const auto a = answer.lock()) {
            a->answered = true;
            a->folder = folder;
        }
    });
}

void LandingProjectForm::take_folder_answer(LandingRecentModel& projects) {
    if (!native_request_ || folder_for_ == FolderFor::none) return;
    std::string folder;
    if (!chosen_folder_.empty()) folder = chosen_folder_;   // the driver's `landing choose`
    else if (folder_answer_ && folder_answer_->answered) folder = folder_answer_->folder;
    else return;
    const FolderFor what = folder_for_;
    folder_for_ = FolderFor::none;
    native_request_ = false;
    folder_answer_.reset();
    chosen_folder_.clear();
    if (folder.empty()) return;   // Cancel
    if (what == FolderFor::open_project) projects.request_open(caliper_host::project_folder(folder));
    else new_location_ = folder;
}

// The in-app folder dialog (the vendored ImGuiFileDialog, as JetBrains shows its
// own Select Path dialog), over the content area beside the rail, on the
// platforms without a native chooser: Open Project's folder, or New Project's
// location.
void LandingProjectForm::open_folder_dialog(FolderFor what, const std::string& start) {
    IGFD::FileDialogConfig config;
    config.path = start;
    config.flags = ImGuiFileDialogFlags_Modal | ImGuiFileDialogFlags_DontShowHiddenFiles;
    const bool open = what == FolderFor::open_project;
    // A null filter makes it a folder chooser.
    ImGuiFileDialog::Instance()->openDialog(open ? "open_project" : "location", open ? "Open Project" : "Location",
                                            nullptr, config);
    folder_for_ = what;
    chosen_folder_.clear();
}

void LandingProjectForm::finish_dialog(FolderFor what, const std::string& chosen, LandingRecentModel& projects) {
    folder_for_ = FolderFor::none;
    chosen_folder_.clear();
    if (chosen.empty()) return;
    if (what == FolderFor::open_project) projects.request_open(caliper_host::project_folder(chosen));
    else new_location_ = chosen;
}
