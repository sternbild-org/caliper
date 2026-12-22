#include "cli/cli.h"
#include <io.h>
#include <cstdio>
#include "cli/platform/tools.h"
#include "cli/cli_build.h"

namespace caliper_host {
bool input_is_terminal() { return ::_isatty(::_fileno(stdin)) != 0; }

// Windows checks a program by its executable suffix. There is no POSIX execute bit.
bool is_program(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec);
}

const char* home_variable() { return "USERPROFILE"; }
void locate_package_cli(SetupEnvironmentState&, const std::string&) {}
std::string fallback_git() { return {}; }
std::vector<std::string> default_cmake_fallbacks() { return {}; }
// The command runner requires spawn actions and cancellable process groups.
const ToolRunner* tool_runner() { return nullptr; }
}
