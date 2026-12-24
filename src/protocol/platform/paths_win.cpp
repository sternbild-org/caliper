// Windows supplies the roaming data root and executable name. Return owned
// paths and release the shell allocation. No bundle lookup or shared writes.
#include "protocol/platform/paths.h"
#include "protocol/base/app_paths.h"

#include <windows.h>
#include <shlobj.h>
#include <cstdlib>

namespace fs = std::filesystem;
namespace caliper {
namespace platform {
char** environment() { return _environ; }

fs::path app_data_dir() {
    // A process without a roaming profile can still use a local data folder.
    fs::path base;
    PWSTR appdata = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0,
                                       nullptr, &appdata))) {
        base = fs::path(appdata) / L"Caliper";
        CoTaskMemFree(appdata);
    } else {
        base = fs::current_path() / "caliper-data";
    }
    return base;
}

fs::path installed_runtime() { return {}; }
fs::path bundle_runtime(const fs::path&) { return {}; }
fs::path plugins(const fs::path&) { return {}; }
fs::path venv_python() { return "Scripts/python.exe"; }
}  // namespace platform

std::string executable_dir() {
    char buf[MAX_PATH];
    const DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return {};
    return fs::path(buf).parent_path().string();
}

std::string bundle_resources_dir() { return {}; }
}  // namespace caliper
