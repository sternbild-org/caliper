#pragma once
// ============================================================================
// cli_demo.h: Demo Manager local install/update/remove engine,
// and `caliper demo` CLI entry point, shared with the app settings surface.
// ============================================================================
#include "cli/demo_catalog.h"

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
struct SetupEnvironmentState;

enum class DemoInstallStatus {
    BuiltIn,
    NotInstalled,
    Installed,
    UpdateAvailable,
};

const char* demo_status_word(DemoInstallStatus status);

struct DemoStatus {
    DemoSpec spec;
    DemoInstallStatus status = DemoInstallStatus::NotInstalled;
    std::string demo_dir;
    std::string installed_commit;
    std::uint64_t total_download_bytes = 0;
    bool any_size_estimate = false;
    std::vector<std::string> combined_licenses;
    bool features_installed = false;
    bool models_downloaded = false;
};

struct DemoCatalogState {
    std::string runtime_dir;
    std::string demos_dir;
    std::string catalog_source;
    std::vector<DemoStatus> demos;
};

// Formats a download size for display (for example: "0 B", "67 MB", "~14.5 GB").
std::string format_demo_size(std::uint64_t bytes, bool estimate);

// Probes local installation status under <runtime_dir>/demos/<id>/ and combines
// with optional Python feature installation state.
DemoCatalogState probe_demos(const std::string& override_runtime_dir = {},
                             const std::string& override_catalog_path = {},
                             const SetupEnvironmentState* probed_setup = nullptr,
                             std::string* error = nullptr);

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

// Installs an external demo into <runtime_dir>/demos/<id>/. Returns 0 on success.
int install_demo(const std::string& id_or_example_id,
                 const DemoInstallOptions& opts,
                 std::ostream& out,
                 std::ostream& err);

// Updates one external demo when `optional_id_or_example_id` is non-empty, or all
// installed demos with an available update when empty. Returns 0 on success.
int update_demos(const std::string& optional_id_or_example_id,
                 const DemoInstallOptions& opts,
                 std::ostream& out,
                 std::ostream& err);

// Removes an installed external demo from <runtime_dir>/demos/<id>/. Returns 0 on success.
int remove_demo(const std::string& id_or_example_id,
                const DemoInstallOptions& opts,
                std::ostream& out,
                std::ostream& err);

// Entry point for `caliper demo`.
int run_demo(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err);

}  // namespace caliper_host
