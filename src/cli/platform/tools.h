// Caliper CLI uses ToolRunner to run external programs for builds, setup and demos.
// The platform owns the runner. Its methods run on the caller's thread and
// keep no state between calls. The caller owns the output streams and buffers.
// If the platform has no runner, tool_runner() returns nullptr and
// require_tools() reports an error and returns false.
#pragma once

#include "cli/cli_demo.h"
#include "cli/cli_setup.h"

#include <filesystem>
#include <ostream>
#include <set>

namespace caliper_host {
// Caliper CLI calls this once before it starts threads or children.
// If the process cannot keep child status, the command must fail at startup.
bool prepare_tool_processes();
bool is_program(const std::filesystem::path& file);
std::string program_name(const char* command);
void locate_package_cli(SetupEnvironmentState& state, const std::string& override_home_dir);
std::string fallback_git();
bool demo_cancelled(const DemoInstallOptions& options);
std::string trim_output(const std::string& text);

// The catalog and package search work without a child process. Commands
// that run tools must check for a runner before they modify the workspace.
struct ToolRunner {
    virtual ~ToolRunner() = default;
    virtual int build(const std::vector<std::string>& args, std::ostream& out, std::string* text) const = 0;
    virtual bool probe_python(const std::string& python, const std::vector<std::string>& modules,
                              std::string* output) const = 0;
    virtual int run_uv(const std::vector<std::string>& args, const std::string& runtime_dir,
                       const char* action, std::ostream& out, std::ostream& err) const = 0;
    virtual bool capture(const std::vector<std::string>& args, const std::set<std::string>& unset,
                         std::string* output) const = 0;
    virtual int run_demo_tool(const std::vector<std::string>& args, const std::string& cwd,
                              const std::vector<std::pair<std::string, std::string>>& overrides,
                              const std::set<std::string>& unset, const DemoInstallOptions& options,
                              std::ostream& out, std::ostream& err, std::string* output = nullptr) const = 0;
};
const ToolRunner* tool_runner();
bool require_tools(const char* command, std::ostream& err);
}
