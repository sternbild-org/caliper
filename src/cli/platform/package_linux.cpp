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
            state.cli_layout = CliLayout::Executable;
            state.cli_link_path = (resources.parent_path().parent_path() / "bin" / "caliper").string();
            // The installer owns the choice of shell profile. Older packages
            // do not support the query and expose only the executable.
            const auto* runner = tool_runner();
            std::string profile;
            if (runner && runner->capture({"/bin/sh", state.installer_script, "--cli-profile"}, {}, &profile)) {
                state.profile_path = trim_output(profile);
            }
        }
    }
}

std::vector<std::string> default_cmake_fallbacks() { return {}; }
}
