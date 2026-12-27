#pragma once
// ============================================================================
// cli_demo.h: Demo Manager local install/update/remove engine,
// and `caliper demo` CLI entry point, shared with the app settings surface.
// ============================================================================
#include "cli/demo_catalog.h"
#include "cli/demo_folder.h"
#include "cli/demo_install.h"
#include "cli/demo_report.h"
#include "cli/demo_status.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <istream>
#include <ostream>
#include <string>
#include <vector>

namespace caliper_host {

struct CommandLine;
struct CliContext;

struct DemoInstallOptions {
    bool accept_license = false;
    bool no_models = false;
    bool json_output = false;
    std::string override_runtime_dir;
    std::string override_catalog_path;
    std::string exe_dir;
    std::string host_version;        // empty defaults to kHostVersionStr
    std::istream* input = nullptr;
    bool input_is_tty = false;
    // Optional async cancellation & live progress hooks (used by the Settings UI).
    const std::atomic<bool>* cancel = nullptr;
    std::function<void(std::int64_t)> on_child_pid;
    std::function<void(const std::string&)> on_progress;
};

inline void emit_progress(const DemoInstallOptions& opts, const std::string& msg) {
    if (opts.on_progress && !msg.empty()) opts.on_progress(msg);
}

// Entry point for `caliper demo`.
int run_demo(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err);

}  // namespace caliper_host
