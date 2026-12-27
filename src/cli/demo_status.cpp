// The demo status probe compares each catalog entry with the local installation.
#include "cli/demo_status.h"

#include "cli/cli_setup.h"
#include "cli/demo_checkout.h"
#include "cli/demo_receipt.h"
#include "cli/demo_requirements.h"
#include "cli/platform/tools.h"
#include "protocol/base/app_paths.h"

#include <filesystem>
#include <utility>

namespace caliper_host {

namespace fs = std::filesystem;

std::string resolve_runtime_dir_for_demos(const std::string& override_runtime_dir) {
    if (!override_runtime_dir.empty()) return override_runtime_dir;
    return caliper::managed_runtime_dir();
}

const char* demo_status_word(DemoInstallStatus status) {
    switch (status) {
        case DemoInstallStatus::BuiltIn: return "built in";
        case DemoInstallStatus::NotInstalled: return "not installed";
        case DemoInstallStatus::Installed: return "installed";
        case DemoInstallStatus::UpdateAvailable: return "update available";
    }
    return "not installed";
}

DemoCatalogState probe_demos(const std::string& override_runtime_dir,
                             const std::string& override_catalog_path,
                             const SetupEnvironmentState* probed_setup,
                             std::string* error) {
    DemoCatalogState state;
    std::vector<DemoSpec> catalog;
    if (!load_demo_catalog(&catalog, &state.catalog_source, error, override_catalog_path)) {
        return state;
    }

    state.runtime_dir = resolve_runtime_dir_for_demos(override_runtime_dir);
    if (!state.runtime_dir.empty()) {
        state.demos_dir = (fs::path(state.runtime_dir) / "demos").string();
    }

    SetupEnvironmentState local_setup;
    const SetupEnvironmentState* setup = probed_setup;
    if (!setup) {
        local_setup = probe_setup_environment(override_runtime_dir);
        setup = &local_setup;
    }

    const std::string git_exe = find_git_executable();

    for (const DemoSpec& spec : catalog) {
        DemoStatus st;
        st.spec = spec;
        st.combined_licenses = compute_combined_licenses(spec);
        for (const DemoDownloadSpec& dl : spec.downloads) {
            st.total_download_bytes += dl.approximate_bytes;
            if (dl.estimate) st.any_size_estimate = true;
        }

        bool all_feats = true;
        for (const std::string& feat_id : spec.python_features) {
            bool found = false;
            for (const SetupFeatureStatus& sf : setup->features) {
                if (sf.id == feat_id && sf.installed) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                all_feats = false;
                break;
            }
        }
        st.features_installed = all_feats;

        if (spec.kind == "built in") {
            st.status = DemoInstallStatus::BuiltIn;
        } else if (state.demos_dir.empty()) {
            st.status = DemoInstallStatus::NotInstalled;
        } else {
            const fs::path demo_dir = fs::path(state.demos_dir) / spec.id;
            st.demo_dir = demo_dir.string();
            std::error_code ec;
            if (!fs::exists(demo_dir, ec)) {
                st.status = DemoInstallStatus::NotInstalled;
            } else {
                const DemoReceipt receipt = DemoReceipt::read(demo_dir);
                st.models_downloaded = receipt.models_downloaded;
                if (tool_runner()) {
                    const fs::path repo_dir = demo_dir / "repo";
                    const fs::path venv_py = demo_dir / "venv" / "bin" / "python";
                    if (fs::is_directory(repo_dir, ec)) {
                        st.installed_commit = DemoCheckout(git_exe, demo_dir).head();
                    }
                    const bool has_venv = fs::is_regular_file(venv_py, ec);
                    if (fs::is_directory(repo_dir, ec) && !spec.commit.empty() &&
                        receipt.present && receipt.installed_commit == spec.commit &&
                        st.installed_commit == spec.commit && has_venv) {
                        st.status = DemoInstallStatus::Installed;
                    } else {
                        st.status = DemoInstallStatus::UpdateAvailable;
                    }
                } else {
                    st.status = DemoInstallStatus::UpdateAvailable;
                }
            }
        }
        state.demos.push_back(std::move(st));
    }
    return state;
}

}  // namespace caliper_host
