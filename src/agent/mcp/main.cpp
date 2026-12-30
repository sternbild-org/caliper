// caliper-mcp: the stdio MCP server that an outside agent launches to drive
// the running Caliper app (design/mcp-server.md). Standard output carries
// MCP messages only; diagnostics go to standard error.
#include <agent/mcp/server.h>

#include "core/names_gen.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace {

const std::string& usage_text() {
    static const std::string text =
        "usage: caliper-mcp [--api-file <path>] [--docs <dir>] [--sdk <dir>] [--origin mcp|agent]\n"
        "       caliper-mcp --version | --help\n"
        "\n"
        "Serves MCP on standard input and output and drives running " +
        std::string(caliper_names::kProductAppTitle) + " through\n" +
        std::string(caliper_names::kProductHttpApiTitle) +
        ". The API file is api.json in the app-data folder (CALIPER_DATA_DIR moves it)\n"
        "unless --api-file names another. --docs and --sdk expose the documentation pages and the\n" +
        std::string(caliper_names::kProductSdkTitle) +
        " headers as resources. A command that needs review returns an approval ID at once.\n";
    return text;
}

int usage_error(std::string message) {
    // An unknown argument can contain line breaks. Keep the error on one line.
    for (char& c : message) {
        if (c == '\r' || c == '\n') c = ' ';
    }
    std::fprintf(stderr, "caliper-mcp: %s\ncaliper-mcp: Run 'caliper-mcp --help' for usage.\n", message.c_str());
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    caliper_builder::mcp::ServerOptions options;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        std::string value;
        bool has_value = false;
        const auto eq = arg.find('=');
        if (arg.rfind("--", 0) == 0 && eq != std::string::npos) {
            value = arg.substr(eq + 1);
            arg = arg.substr(0, eq);
            has_value = true;
        }
        auto take = [&](const char* name) -> bool {
            if (has_value) return true;
            if (i + 1 >= argc) return false;
            value = argv[++i];
            (void)name;
            return true;
        };
        if (arg == "--help" || arg == "-h") {
            std::fputs(usage_text().c_str(), stdout);
            return 0;
        }
        if (arg == "--version") {
            std::printf("caliper-mcp %s\n", caliper_builder::mcp::server_version());
            return 0;
        }
        if (arg == "--api-file" || arg == "--docs" || arg == "--sdk" || arg == "--origin") {
            if (!take(arg.c_str()) || value.empty()) return usage_error(arg + " needs a value");
            if (arg == "--api-file") options.api_file = value;
            else if (arg == "--docs") options.docs_dir = value;
            else if (arg == "--sdk") options.sdk_dir = value;
            else if (arg == "--origin") {
                if (value != "mcp" && value != "agent") return usage_error("--origin is mcp or agent");
                options.origin = value;
            }
            continue;
        }
        return usage_error("unknown argument: " + arg);
    }
    return caliper_builder::mcp::run_stdio_server(options);
}
