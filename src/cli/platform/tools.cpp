#include "cli/platform/tools.h"
#include "cli/cli.h"

#include <cctype>

namespace caliper_host {
std::string program_name(const char* command) {
    return std::string(command) + CALIPER_EXECUTABLE_SUFFIX;
}

bool require_tools(const char* command, std::ostream& err) {
    if (tool_runner()) return true;
    err << "caliper: " << windows_unavailable_message(command) << "\n";
    return false;
}

std::string trim_output(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

bool demo_cancelled(const DemoInstallOptions& opts) {
    return opts.cancel && opts.cancel->load();
}

}
