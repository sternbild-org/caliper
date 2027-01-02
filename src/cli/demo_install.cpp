// Each call owns its installation sequence and the result for each demo.
#include "cli/demo_install.h"

#include "cli/cli_demo.h"
#include "cli/cli_setup.h"
#include "cli/demo_catalog.h"
#include "cli/demo_checkout.h"
#include "cli/demo_downloads.h"
#include "cli/demo_environment.h"
#include "cli/demo_folder.h"
#include "cli/demo_receipt.h"
#include "cli/demo_requirements.h"
#include "cli/demo_status.h"
#include "cli/platform/tools.h"
#include "cli/usage_gen.h"
#include "protocol/base/app_paths.h"
#include "protocol/env_gen.h"
#include "protocol/net/json.h"

#include <cstdlib>
#include <filesystem>
#include <ostream>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace caliper_host {

namespace fs = std::filesystem;

namespace {

// One caller owns the sequence and the result of each demo in this call.
// The caller keeps the options and both streams alive until the call returns.
class DemoInstallation {
public:
    DemoInstallation(const DemoInstallOptions& options, std::ostream& output, std::ostream& errors)
        : opts(options), out(output), err(errors) {}

    int install(const std::string& id_or_example_id);
    int update(const std::string& optional_id_or_example_id);

private:
    bool update_one(const DemoSpec& demo, const std::string& runtime_dir, const std::string& git_exe,
                    const std::string& uv_exe, const std::string& managed_python, const std::string& bundled_wheel);
    bool apply(const DemoSpec& demo, DemoFolder& folder, const std::string& git_exe,
               const DemoEnvironment& environment, const std::vector<std::string>& combined_licenses,
               const DemoReceipt* previous);

    const DemoInstallOptions& opts;
    std::ostream& out;
    std::ostream& err;
    caliper_net::Json item;
};

int DemoInstallation::install(const std::string& id_or_example_id) {
    if (!require_tools("caliper demo", err)) return 1;
    std::vector<DemoSpec> catalog;
    std::string cat_err;
    if (!load_demo_catalog(&catalog, nullptr, &cat_err, opts.override_catalog_path)) {
        err << kDemoErrorPrefix << cat_err << "\n";
        return 1;
    }

    const DemoSpec* demo_ptr = find_demo_by_id(catalog, id_or_example_id);
    if (!demo_ptr) {
        err << kDemoErrorPrefix << "unknown demo: " << id_or_example_id << "\n";
        return 1;
    }
    const DemoSpec& demo = *demo_ptr;

    if (demo.kind == "built in") {
        err << kDemoErrorPrefix << "demo '" << demo.id
            << "' is built into Caliper App; run '" << kSetupPrefix << "examples' for its Python dependencies\n";
        return 1;
    }

    std::string ver_err;
    if (!check_caliper_min(demo, opts.host_version, &ver_err)) {
        err << kDemoErrorPrefix << ver_err << "\n";
        return 1;
    }

    if (demo.repository.empty() || demo.commit.empty()) {
        err << kDemoErrorPrefix << "demo '" << demo.id << "' is missing repository or commit pin\n";
        return 1;
    }

    const std::string runtime_dir = resolve_runtime_dir_for_demos(opts.override_runtime_dir);
    if (runtime_dir.empty()) {
        err << kDemoErrorPrefix << "runtime folder is unknown (set " << caliper_env::kDataDir << ")\n";
        return 1;
    }

    DemoFolder folder(runtime_dir, demo);
    const auto& demo_dir = folder.path();
    if (folder.exists()) {
        err << kDemoErrorPrefix << "demo '" << demo.id << "' already exists in " << demo_dir.string()
            << "; run '" << kDemoUpdatePrefix << demo.id << "' or '" << kDemoRemovePrefix << demo.id << "'\n";
        return 1;
    }

    const std::vector<std::string> combined_licenses = compute_combined_licenses(demo);
    if (!check_or_prompt_licenses(demo, combined_licenses, opts, out, err)) {
        return 1;
    }

    const std::string git_exe = find_git_executable();
    if (git_exe.empty()) {
        err << kDemoErrorPrefix << "git was not found on PATH\n";
        return 1;
    }
    const std::string uv_exe = find_setup_uv(runtime_dir, std::getenv("PATH"));
    if (uv_exe.empty()) {
        err << kDemoErrorPrefix << kUvNotFound << '\n';
        return 1;
    }
    const std::string managed_python = find_managed_python_for_runtime(opts.override_runtime_dir, runtime_dir);
    const std::string bundled_wheel = find_bundled_wheel(caliper::bundle_resources_dir(), runtime_dir);

    const DemoEnvironment environment(demo_dir, runtime_dir, uv_exe, managed_python, bundled_wheel);
    if (!apply(demo, folder, git_exe, environment, combined_licenses, nullptr)) return 1;
    if (opts.json_output) out << item.dump() << "\n";
    return 0;
}

int DemoInstallation::update(const std::string& optional_id_or_example_id) {
    if (!require_tools("caliper demo", err)) return 1;
    std::string probe_err;
    const SetupEnvironmentState empty_setup;
    const DemoCatalogState catalog_state =
        probe_demos(opts.override_runtime_dir, opts.override_catalog_path, &empty_setup, &probe_err);
    if (!probe_err.empty()) {
        err << kDemoErrorPrefix << probe_err << "\n";
        return 1;
    }

    const std::string runtime_dir = catalog_state.runtime_dir;
    if (runtime_dir.empty()) {
        err << kDemoErrorPrefix << "runtime folder is unknown (set " << caliper_env::kDataDir << ")\n";
        return 1;
    }

    const std::string git_exe = find_git_executable();
    const std::string uv_exe = find_setup_uv(runtime_dir, std::getenv("PATH"));
    const std::string managed_python = find_managed_python_for_runtime(opts.override_runtime_dir, runtime_dir);
    const std::string bundled_wheel = find_bundled_wheel(caliper::bundle_resources_dir(), runtime_dir);

    if (!optional_id_or_example_id.empty()) {
        const DemoStatus* target = nullptr;
        for (const DemoStatus& st : catalog_state.demos) {
            if (st.spec.id == optional_id_or_example_id ||
                (!st.spec.example_id.empty() && st.spec.example_id == optional_id_or_example_id) ||
                (!st.spec.id.empty() && ("ai.caliperapp." + st.spec.id) == optional_id_or_example_id)) {
                target = &st;
                break;
            }
        }
        if (!target) {
            err << kDemoErrorPrefix << "unknown demo: " << optional_id_or_example_id << "\n";
            return 1;
        }
        if (target->spec.kind == "built in") {
            err << kDemoErrorPrefix << "demo '" << target->spec.id
                << "' is built into Caliper App and cannot be updated separately\n";
            return 1;
        }
        if (target->status == DemoInstallStatus::NotInstalled) {
            err << kDemoErrorPrefix << "demo '" << target->spec.id << "' is not installed; run '"
                << kDemoInstallPrefix << target->spec.id << "' first\n";
            return 1;
        }
        if (git_exe.empty()) {
            err << kDemoErrorPrefix << "git was not found on PATH\n";
            return 1;
        }
        if (uv_exe.empty()) {
            err << kDemoErrorPrefix << kUvNotFound << '\n';
            return 1;
        }
        if (!update_one(target->spec, runtime_dir, git_exe, uv_exe, managed_python, bundled_wheel)) return 1;
        if (opts.json_output) {
            item.set("action", "update");
            out << item.dump() << "\n";
        }
        return 0;
    }

    std::vector<const DemoStatus*> pending;
    for (const DemoStatus& st : catalog_state.demos) {
        if (st.spec.kind == "external" && st.status == DemoInstallStatus::UpdateAvailable) {
            pending.push_back(&st);
        }
    }
    if (pending.empty()) {
        if (opts.json_output) {
            using caliper_net::Json;
            Json j = Json::object();
            j.set("action", "update");
            j.set("updated", Json::array());
            out << j.dump() << "\n";
        } else {
            out << "all installed demos are up to date\n";
        }
        return 0;
    }

    if (git_exe.empty()) {
        err << kDemoErrorPrefix << "git was not found on PATH\n";
        return 1;
    }
    if (uv_exe.empty()) {
        err << kDemoErrorPrefix << kUvNotFound << '\n';
        return 1;
    }

    caliper_net::Json updated_arr = caliper_net::Json::array();
    for (const DemoStatus* target : pending) {
        if (!update_one(target->spec, runtime_dir, git_exe, uv_exe, managed_python, bundled_wheel)) return 1;
        if (opts.json_output) updated_arr.push(std::move(item));
    }

    if (opts.json_output) {
        using caliper_net::Json;
        Json j = Json::object();
        j.set("action", "update");
        j.set("updated", std::move(updated_arr));
        out << j.dump() << "\n";
    }
    return 0;
}

bool DemoInstallation::update_one(const DemoSpec& demo, const std::string& runtime_dir, const std::string& git_exe,
                                  const std::string& uv_exe, const std::string& managed_python,
                                  const std::string& bundled_wheel) {
    if (demo_cancelled(opts)) {
        err << kDemoErrorPrefix << "cancelled\n";
        return false;
    }
    std::string ver_err;
    if (!check_caliper_min(demo, opts.host_version, &ver_err)) {
        err << kDemoErrorPrefix << ver_err << "\n";
        return false;
    }
    if (demo.repository.empty() || demo.commit.empty()) {
        err << kDemoErrorPrefix << "demo '" << demo.id << "' is missing repository or commit pin\n";
        return false;
    }

    DemoFolder folder(runtime_dir, demo);
    const auto& demo_dir = folder.path();
    const DemoEnvironment environment(demo_dir, runtime_dir, uv_exe, managed_python, bundled_wheel);

    const DemoReceipt prev = DemoReceipt::read(demo_dir);
    const std::vector<std::string> combined_licenses = compute_combined_licenses(demo);
    std::set<std::string> prev_lics(prev.accepted_licenses.begin(), prev.accepted_licenses.end());
    std::vector<std::string> unaccepted;
    for (const std::string& lic : combined_licenses) {
        if (prev_lics.count(lic) == 0) unaccepted.push_back(lic);
    }
    if (!check_or_prompt_licenses(demo, unaccepted, opts, out, err)) {
        return false;
    }

    return apply(demo, folder, git_exe, environment, combined_licenses, &prev);
}

bool DemoInstallation::apply(const DemoSpec& demo, DemoFolder& folder, const std::string& git_exe,
                             const DemoEnvironment& environment, const std::vector<std::string>& combined_licenses,
                             const DemoReceipt* previous) {
    // Only updates have a previous receipt, even if its file was absent.
    const bool update = previous != nullptr;
    if (update) {
        if (!folder.prepare_update(err)) return false;
    } else if (!folder.prepare_install(err)) {
        return false;
    }

    const auto& demo_dir = folder.path();
    DemoCheckout checkout(git_exe, demo_dir);
    const auto mode = update ? DemoCheckout::Mode::Update : DemoCheckout::Mode::Install;
    if (!checkout.prepare(mode, demo, opts, out, err)) return false;
    const auto& actual_commit = checkout.revision();
    std::error_code ec;
    if (!update || !fs::is_regular_file(environment.python(), ec)) {
        emit_progress(opts, "Creating Python environment...");
        if (!environment.create(demo, opts, out, err)) return false;
    }
    if (!environment.install_packages(demo, opts, out, err)) return false;

    DemoDownloads downloads(demo, demo_dir, update && previous->models_downloaded);
    if (!downloads.run(environment, opts, out, err)) return false;
    const bool models_downloaded = downloads.complete();

    std::string write_err;
    if (!DemoReceipt::write(demo_dir, demo, actual_commit, combined_licenses, models_downloaded, &write_err)) {
        err << kDemoErrorPrefix << write_err << "\n";
        return false;
    }

    if (!update) folder.keep_installation();

    if (opts.json_output) {
        item = caliper_net::Json::object();
        if (!update) item.set("action", "install");
        item.set("id", demo.id);
        item.set("status", "installed");
        item.set("installed_commit", actual_commit);
        item.set("pinned_commit", demo.commit);
        item.set("demo_dir", demo_dir.string());
        item.set("models_downloaded", models_downloaded);
        item.set("hf_home", (demo_dir / "models" / "hf").string());
        item.set("torch_home", (demo_dir / "models" / "torch").string());
    } else if (update) {
        out << "updated demo " << demo.id << " to " << actual_commit << " in " << demo_dir.string() << "\n";
    } else {
        out << "installed demo " << demo.id << " at " << actual_commit << " in " << demo_dir.string() << "\n";
    }
    return true;
}

}  // namespace

int install_demo(const std::string& id_or_example_id,
                 const DemoInstallOptions& opts,
                 std::ostream& out,
                 std::ostream& err) {
    return DemoInstallation(opts, out, err).install(id_or_example_id);
}

int update_demos(const std::string& optional_id_or_example_id,
                 const DemoInstallOptions& opts,
                 std::ostream& out,
                 std::ostream& err) {
    return DemoInstallation(opts, out, err).update(optional_id_or_example_id);
}

}  // namespace caliper_host
