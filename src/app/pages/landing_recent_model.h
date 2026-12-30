// Keep recent projects and their pending actions on the start screen.
// The view draws the rows. The screen opens folders after the frame.
#pragma once

#include "app/pages/recent_workspaces.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// The frame thread owns the project rows, selection and deferred requests.
class LandingRecentModel {
public:
    // A recent project as Projects lists it this frame.
    struct Row {
        std::string path;
        std::string name;     // the folder name
        std::string parent;   // the parent folder, the home folder written "~"
        bool exists = true;
        bool open = false;
    };

    const std::vector<Row>& rows() const { return recent_; }
    const std::vector<size_t>& shown() const { return recent_shown_; }
    const std::string& text() const { return recent_text_; }
    const std::string& selected() const { return selected_project_; }
    void select(const std::string& path) { selected_project_ = path; }
    void select_when_visible(const std::string& path) { pending_project_select_ = path; }
    void invalidate() { recent_revision_ = ~uint64_t(0); }

    static std::string display_path(const std::string& path);
    void rebuild(const std::vector<caliper_host::RecentProject>* recent, uint64_t revision,
                 const std::string& open_project, const std::string& command);
    void keep_selection(const std::string& open_project);
    void open(const Row& row);
    void request_open(const std::string& folder) { pending_open_project_ = folder; }
    void request_remove(const std::string& path) { pending_remove_recent_ = path; }
    void request_reveal(const std::string& path) { pending_show_in_finder_ = path; }
    std::string take_open();
    std::string take_remove();
    std::string take_reveal();

private:
    std::string selected_project_;   // folder of the selected recent project
    std::string pending_project_select_;   // select_project(): applied once the row is listed
    std::string open_project_;       // open project of the last frame
    std::vector<Row> recent_;  // the recent projects, with existence and openness
    std::vector<size_t> recent_shown_;   // of which those the command line matches
    std::string recent_text_;        // recent_rows()
    uint64_t recent_revision_ = ~uint64_t(0);   // revision at the last rebuild
    std::string recent_open_for_;    // project at the last check of open flags
    std::string pending_open_project_;     // a folder to open as the workspace after the frame
    std::string pending_remove_recent_;    // a folder to take off the recent list after the frame
    std::string pending_show_in_finder_;   // a folder to show in Finder after the frame
};
