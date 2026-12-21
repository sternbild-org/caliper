// Format file paths for display.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/application.h"
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

// `path` relative to the workspace when it is in it, such as
// instruments/run42-dashboard/run42-dashboard.blueprint.toml; otherwise as
// home_relative() writes it.
std::string CaliperApp::workspace_relative(const std::string& path) const {
    namespace fs = std::filesystem;
    if (!workspace_dir_.empty()) {
        std::error_code ec;
        for (const bool canonical : {false, true}) {
            const fs::path p = canonical ? fs::weakly_canonical(path, ec) : fs::path(path);
            const fs::path w = canonical ? fs::weakly_canonical(workspace_dir_, ec) : fs::path(workspace_dir_);
            if (ec) break;
            const fs::path rel = p.lexically_relative(w);
            if (!rel.empty() && *rel.begin() != "..") return rel.generic_string();
        }
    }
    return home_relative(path);
}

// `path` with the user's home folder written as "~"; unchanged when it is
// not under home or home is unknown.
std::string CaliperApp::home_relative(const std::string& path) {
#ifdef _WIN32
    const char* home = std::getenv("USERPROFILE");
#else
    const char* home = std::getenv("HOME");
#endif
    if (!home || !*home) return path;
    std::string h = home;
    while (h.size() > 1 && (h.back() == '/' || h.back() == '\\')) h.pop_back();
    if (path.compare(0, h.size(), h) != 0) return path;
    if (path.size() == h.size()) return "~";
    const char next = path[h.size()];
    if (next != '/' && next != '\\') return path;   // A sibling can share the home folder prefix.
    return "~" + path.substr(h.size());
}
