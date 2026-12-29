#include "cli/platform/tools.h"
#include "cli/cli_build.h"

namespace caliper_host {
namespace fs = std::filesystem;
void locate_package_cli(SetupEnvironmentState& state, const std::string&) {
    // The Linux package puts install.sh in <prefix>/share/caliper.
    // The app in <prefix>/bin also serves as the CLI.
    if (!state.installer_script.empty()) {
        const fs::path resources = fs::path(state.installer_script).parent_path();
        if (resources.filename() == "caliper" && resources.parent_path().filename() == "share") {
            state.cli_link_path = (resources.parent_path().parent_path() / "bin" / "caliper").string();
        }
    }
}

std::vector<std::string> default_cmake_fallbacks() { return {}; }
}
