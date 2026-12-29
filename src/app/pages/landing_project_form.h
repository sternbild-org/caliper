// Keep project form values and resolve one folder request at a time.
// The screen supplies the start folder and forwards requests to open a project.
#pragma once

#include "app/platform/folder_picker.h"

#include <memory>
#include <optional>
#include <string>

// The frame thread owns the form. The platform answers between frames.
class LandingProjectForm {
public:
    // What the folder dialog answers.
    enum class FolderFor { none, open_project, location };

    void request_new() { new_project_open_ = true; }
    bool begin_new();
    void request_open() { open_dialog_ = true; }
    bool take_open();
    const std::string& name() const { return new_name_; }
    const std::string& location() const { return new_location_; }
    const std::string& error() const { return new_error_; }
    void refuse(const std::string& why);
    void edit_name();
    void edit_location();

    bool waiting() const { return folder_for_ != FolderFor::none; }
    bool shows_dialog(FolderFor what) const { return folder_for_ == what && !native_request_; }
    const std::string& chosen_folder() const { return chosen_folder_; }
    bool choose_folder(const std::string& folder);
    void request_folder(const caliper_host::FolderChooser& choose, FolderFor what, const std::string& start);
    // Only Open Project returns a folder for the screen to open.
    std::optional<std::string> take_folder_answer();
    std::optional<std::string> finish_dialog(FolderFor what, const std::string& chosen);

private:
    void edit(const char* key, const char* label, std::string& text);
    void open_folder_dialog(FolderFor what, const std::string& start);

    // New Project's form and the folder request.
    bool new_project_open_ = false;  // the form opens on the next frame
    std::string new_name_, new_location_, new_error_;
    FolderFor folder_for_ = FolderFor::none;   // the folder request that waits answers this
    bool native_request_ = false;    // ... through the platform's chooser, not the in-app dialog
    // The chooser's answer, which arrives between frames: shared with its
    // callback, so a late answer never reaches a request that has ended.
    struct FolderAnswer {
        bool answered = false;
        std::string folder;          // "" for Cancel
    };
    std::shared_ptr<FolderAnswer> folder_answer_;
    std::string chosen_folder_;      // choose_folder(): the in-app dialog's answer on the next frame
    bool open_dialog_ = false;       // F2 / Open Project: the folder dialog opens after the frame
};
