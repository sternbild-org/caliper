#include "app/pages/landing_recent_model.h"

#include "app/pages/landing_filter.h"
#include "app/pages/recent_workspaces.h"
#include "protocol/platform/process.h"

#include <cstdlib>
#include <filesystem>
#include <system_error>
#include <utility>

using caliper_host::matches_filter_terms;
using caliper_host::split_filter_terms;

// A folder as the start screen shows it: the home folder written "~", as VS
// Code's recent list does.
std::string LandingRecentModel::display_path(const std::string& path) {
    const char* home = std::getenv(caliper::platform::home_variable());
    if (!home || !*home) return path;
    const std::string h = std::filesystem::path(home).lexically_normal().string();
    if (path == h) return "~";
    if (path.size() > h.size() && path.compare(0, h.size(), h) == 0 &&
        (path[h.size()] == '/' || path[h.size()] == '\\'))
        return "~" + path.substr(h.size());
    return path;
}

// The recent projects as Projects lists them: each folder's name, its parent
// with the home folder written "~", whether it is there (checked when the list
// changes and when the screen appears, not every frame), whether it is the
// open project, and which rows the command line matches (every term, in any
// case, in the name or the path), as the person types.
void LandingRecentModel::rebuild(const std::vector<caliper_host::RecentProject>* recent, uint64_t revision,
                                 const std::string& open_project, const std::string& command) {
    namespace fs = std::filesystem;
    const bool changed = recent_revision_ != revision || !recent;
    if (changed) {
        recent_revision_ = revision;
        recent_.clear();
        if (recent) {
            for (const caliper_host::RecentProject& p : *recent) {
                Row row;
                row.path = p.path;
                const fs::path path(p.path);
                row.name = path.filename().string();
                if (row.name.empty()) row.name = p.path;
                row.parent = display_path(path.parent_path().string());
                std::error_code ec;
                row.exists = fs::is_directory(path, ec);
                recent_.push_back(std::move(row));
            }
        }
    }
    // Which row is the open project, worked out again when the list or the
    // project changes (it reads the disk). The open project is there: the
    // session makes a new --workspace folder after the list has checked it.
    if (changed || recent_open_for_ != open_project) {
        recent_open_for_ = open_project;
        for (Row& row : recent_) {
            row.open = !open_project.empty() && caliper_host::same_project(row.path, open_project);
            row.exists = row.exists || row.open;
        }
    }
    const std::vector<std::string> terms = split_filter_terms(command);
    recent_shown_.clear();
    recent_text_.clear();
    for (size_t i = 0; i < recent_.size(); ++i) {
        if (!matches_filter_terms(terms, recent_[i].name + '\n' + recent_[i].path)) continue;
        recent_shown_.push_back(i);
        if (!recent_text_.empty()) recent_text_ += ',';
        recent_text_ += recent_[i].name;
        if (recent_[i].open) recent_text_ += ":OPEN";
        else if (!recent_[i].exists) recent_text_ += ":NOT FOUND";
    }
}

void LandingRecentModel::keep_selection(const std::string& open_project) {
    // The project that just opened takes the selection; otherwise a hidden or
    // missing selection goes to the open project, else the top row.
    const bool opened = open_project != open_project_;
    open_project_ = open_project;
    bool visible = false;
    std::string open_row;
    for (const size_t i : recent_shown_) {
        visible = visible || recent_[i].path == selected_project_;
        if (recent_[i].open) open_row = recent_[i].path;
    }
    if (opened && !open_row.empty()) selected_project_ = open_row;
    else if (!visible)
        selected_project_ = !open_row.empty()       ? open_row
                            : recent_shown_.empty() ? std::string()
                                                    : recent_[recent_shown_.front()].path;
    // select_project(), once its row is listed.
    if (!pending_project_select_.empty()) {
        for (const size_t i : recent_shown_) {
            if (!caliper_host::same_project(recent_[i].path, pending_project_select_)) continue;
            selected_project_ = recent_[i].path;
            pending_project_select_.clear();
            break;
        }
    }
}

// A recent project opens when its folder is there; the open project shows its
// workspace again.
void LandingRecentModel::open(const Row& row) {
    selected_project_ = row.path;
    if (row.exists) pending_open_project_ = row.path;
}

std::string LandingRecentModel::take_open() {
    return std::exchange(pending_open_project_, {});
}

std::string LandingRecentModel::take_remove() {
    return std::exchange(pending_remove_recent_, {});
}

std::string LandingRecentModel::take_reveal() {
    return std::exchange(pending_show_in_finder_, {});
}
