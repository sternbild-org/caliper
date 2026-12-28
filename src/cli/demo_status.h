// The demo status probe compares each catalog entry with the local installation.
#pragma once

#include "cli/demo_catalog.h"

namespace caliper_host {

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

// Probes local installation status under <runtime_dir>/demos/<id>/ and combines
// with optional Python feature installation state.
DemoCatalogState probe_demos(const std::string& override_runtime_dir = {},
                             const std::string& override_catalog_path = {},
                             const SetupEnvironmentState* probed_setup = nullptr,
                             std::string* error = nullptr);

std::string resolve_runtime_dir_for_demos(const std::string& override_runtime_dir);

}  // namespace caliper_host
