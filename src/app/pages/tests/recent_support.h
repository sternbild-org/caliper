// Provides temporary project folders and file readers for recent project tests.
#pragma once
#include "protocol/platform/process.h"
// The start screen's recent projects (src/app/pages/recent_workspaces.h) and the
// Projects section that lists them (src/app/pages/landing_screen.h): the list
// file, New Project's folder, the workspace at launch, and the rows, search,
// menu, form, folder chooser and empty state as a person uses them, headless
// with no GPU.
#include <doctest/doctest.h>

#include "../../../../tests/support/headless_landing_ui.h"
#include "app/pages/landing_screen.h"
#include "app/pages/recent_workspaces.h"
#include "runtime/ui/sternbild_theme.h"

#include <atomic>
#include <cmath>
#include <filesystem>
#include <functional>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using caliper_host::RecentProject;
using caliper_host::RecentProjects;

namespace {

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& name) {
        static std::atomic<unsigned long long> seq{0};
        const auto pid = static_cast<unsigned long>(caliper::platform::process_id());
        path = fs::temp_directory_path() /
               ("caliper_recent_projects_tests_" + std::to_string(pid) + "_" + std::to_string(++seq) + "_" + name);
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path);
        // The same folder as the app will name it (macOS's temp folder is a link).
        path = fs::canonical(path);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string str(const std::string& rel) const { return (path / rel).string(); }
};

std::string read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

std::vector<std::string> paths_of(const RecentProjects& list) {
    std::vector<std::string> out;
    for (const RecentProject& p : list.projects()) out.push_back(p.path);
    return out;
}

}  // namespace
