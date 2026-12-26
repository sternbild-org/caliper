#include "cli/platform/tools.h"
#include "cli/cli_build.h"

namespace caliper_host {
namespace fs = std::filesystem;
void locate_package_cli(SetupEnvironmentState& state, const std::string&) {
    // tools/package/install_linux_package.sh puts install.sh in <prefix>/share/caliper and the app, which
    // is also the CLI, in <prefix>/bin. The running package found its installer there.
    if (!state.installer_script.empty()) {
        const fs::path resources = fs::path(state.installer_script).parent_path();
        if (resources.filename() == "caliper" && resources.parent_path().filename() == "share") {
            state.cli_link_path = (resources.parent_path().parent_path() / "bin" / "caliper").string();
        }
    }
}

std::vector<std::string> default_cmake_fallbacks() { return {}; }
}
