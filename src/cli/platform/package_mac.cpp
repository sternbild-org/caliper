#include "cli/platform/tools.h"
#include "cli/cli_build.h"
#include "protocol/base/app_paths.h"

namespace caliper_host {
namespace fs = std::filesystem;
void locate_package_cli(SetupEnvironmentState& state, const std::string& override_home_dir) {
    if (override_home_dir.empty()) {
        const std::string exe = caliper::executable_dir();
        if (!exe.empty()) {
            const fs::path exe_path(exe);
            if (exe_path.filename() == "MacOS" && exe_path.parent_path().filename() == "Contents") {
                const fs::path app_dir = exe_path.parent_path().parent_path();
                const fs::path app_parent = app_dir.parent_path();
                if (app_parent.filename() == "Applications") {
                    const fs::path prefix = app_parent.parent_path();
                    if (!prefix.empty() && prefix != prefix.root_path()) {
                        const fs::path prefix_cli = (prefix / "bin" / "caliper").lexically_normal();
                        const fs::path prefix_venv = (prefix / "share" / "caliper" / "venv").lexically_normal();
                        std::error_code ec1;
                        std::error_code ec2;
                        if (fs::exists(prefix_cli, ec1) || fs::is_directory(prefix_venv, ec2)) {
                            state.cli_link_path = prefix_cli.string();
                        }
                    }
                }
            }
        }
    }
}

std::vector<std::string> default_cmake_fallbacks() {
    return {"/Applications/CMake.app/Contents/bin/cmake"};
}
}
