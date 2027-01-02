// Instrument discovery and workspace commands read the same file names.
#pragma once

#include <filesystem>
#include <string>

namespace caliper_workspace {

// The manifest can name only a direct child of its folder. The 255-byte
// limit applies to one file name, as specified in docs/instruments/manifest.md.
inline bool is_plain_file_name(const std::string& name) {
    if (name.empty() || name.size() > 255 || name == "." || name == "..") return false;
    for (unsigned char c : name)
        if (c == '/' || c == '\\' || c == ':' || c < 0x20 || c == 0x7F) return false;
    return true;
}

inline std::string invalid_blueprint_name(const std::string& name) {
    return "instrument.blueprint is not a plain file name in the instrument's folder: " + name;
}

inline std::string missing_blueprint(const std::string& name, const std::string& manifest = {}) {
    if (manifest.empty()) return "The workspace has no blueprint file " + name + ".";
    return "blueprint file " + name + " not found next to " + manifest;
}

inline std::string blueprint_file_problem(std::filesystem::file_status st, const std::string& name,
                                          const std::string& manifest_file) {
    namespace fs = std::filesystem;
    if (!fs::exists(st)) return missing_blueprint(name, manifest_file);
    // A plain file name cannot leave the folder; a link could, so none is
    // followed, wherever it points.
    if (fs::is_symlink(st))
        return "blueprint file " + name + " is a symbolic link; an instrument's blueprint is a "
               "regular file in its folder";
    if (!fs::is_regular_file(st)) return "blueprint file " + name + " is not a regular file";
    return {};
}

}  // namespace caliper_workspace
