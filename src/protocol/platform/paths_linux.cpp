// Linux uses the XDG data root and a bin/share install prefix. Paths are
// values. A missing prefix gives an empty path. Reads do not change state.
#include "protocol/platform/paths.h"
#include "protocol/base/app_paths.h"

#include <cstdlib>
#include <unistd.h>

namespace fs = std::filesystem;
namespace caliper {
namespace platform {
char** environment() { return environ; }

fs::path app_data_dir() {
    // XDG Base Directory specifies .local/share when XDG_DATA_HOME is empty.
    // Processes without a home use a temporary root.
    fs::path base;
    const char* xdg = std::getenv("XDG_DATA_HOME");
    if (xdg && *xdg) {
        base = fs::path(xdg) / "caliper";
    } else {
        const char* home = std::getenv("HOME");
        base = fs::path(home ? home : "/tmp") / ".local" / "share" / "caliper";
    }
    return base;
}

// An installed app uses the Python runtime from its own prefix first.
fs::path installed_runtime() { return bundle_resources_dir(); }
fs::path bundle_runtime(const fs::path&) { return {}; }
fs::path plugins(const fs::path&) { return {}; }
}  // namespace platform

std::string executable_dir() {
    std::error_code ec;
    const fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    return ec ? std::string() : exe.parent_path().string();
}

std::string bundle_resources_dir() {
    const fs::path exe_dir(executable_dir());
    if (exe_dir.filename() == "bin") {
        const fs::path resources = exe_dir.parent_path() / "share" / "caliper";
        std::error_code ec;
        if (fs::is_regular_file(resources / "demos.json", ec)) return resources.string();
    }
    return {};
}
}  // namespace caliper
