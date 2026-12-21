// Read the process environment and bundle layout. The caller owns each path.
// Missing bundle components return an empty path. No shared state changes.
#include "protocol/platform/paths.h"
#include "protocol/base/app_paths.h"

#include <crt_externs.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <cstdlib>
#include <vector>

namespace fs = std::filesystem;
namespace caliper {
namespace platform {
char** environment() { return *_NSGetEnviron(); }

fs::path app_data_dir() {
    // Use a temporary root when a process has no home directory.
    const char* home = std::getenv("HOME");
    return fs::path(home ? home : "/tmp") / "Library" / "Application Support" / "Caliper";
}

fs::path plugins(const fs::path& exe_dir) {
    if (exe_dir.filename() == "MacOS") {
        const fs::path plugins = exe_dir.parent_path() / "PlugIns";
        std::error_code ec;
        if (fs::is_directory(plugins, ec)) return plugins.string();
    }
    return {};
}

// The Mac bundle places the runtime beside the app or under its install prefix.
fs::path installed_runtime() { return {}; }
fs::path bundle_runtime(const fs::path& exe_path) {
    std::error_code ec;
    if (exe_path.filename() == "MacOS" && exe_path.parent_path().filename() == "Contents") {
        const fs::path app_dir = exe_path.parent_path().parent_path();
        const fs::path app_parent = app_dir.parent_path();
        if (app_parent.filename() == "Applications") {
            const fs::path prefix_share =
                (app_parent.parent_path() / "share" / "caliper").lexically_normal();
            if (fs::is_directory(prefix_share / "venv", ec)) return prefix_share;
            ec.clear();
        }
        const fs::path direct_share =
            (app_parent / "share" / "caliper").lexically_normal();
        if (fs::is_directory(direct_share / "venv", ec)) return direct_share;
        ec.clear();
    }
    return {};
}
}  // namespace platform

std::string executable_dir() {
    std::string raw;
    // dyld reports the required length when the local buffer is too small.
    char buf[PATH_MAX];
    uint32_t size = sizeof(buf);
    if (_NSGetExecutablePath(buf, &size) == 0) {
        raw = buf;
    } else if (size > 0) {
        std::vector<char> dyn(size);
        if (_NSGetExecutablePath(dyn.data(), &size) != 0) return {};
        raw = dyn.data();
    } else {
        return {};
    }
    std::error_code ec;
    fs::path exe = fs::canonical(fs::path(raw), ec);
    if (ec) {
        ec.clear();
        exe = fs::weakly_canonical(fs::path(raw), ec);
        if (ec) exe = fs::path(raw);
    }
    return exe.parent_path().string();
}

std::string bundle_resources_dir() {
    const std::string dir = executable_dir();
    if (dir.empty()) return {};
    const fs::path exe_dir(dir);
    if (exe_dir.filename() == "MacOS") {
        const fs::path res = (exe_dir.parent_path() / "Resources").lexically_normal();
        std::error_code ec;
        if (fs::is_directory(res, ec)) {
            std::error_code can_ec;
            const fs::path canon = fs::canonical(res, can_ec);
            return (can_ec ? res : canon).string();
        }
    }
    return {};
}
}  // namespace caliper
