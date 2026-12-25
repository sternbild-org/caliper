// The demo command installs, updates and removes local demos.
#include "cli/cli_demo.h"
#include "cli/demo_environment.h"
#include "cli/demo_checkout.h"
#include "cli/demo_receipt.h"
#include "cli/demo_requirements.h"

#include "protocol/base/app_paths.h"
#include "cli/cli_setup.h"
#include "cli/demos_gen.h"
#include "protocol/env_gen.h"
#include "cli/cli.h"
#include "runtime/instrument_host/host_version.h"
#include "protocol/net/json.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "cli/platform/tools.h"
#include "protocol/platform/paths.h"
#include "protocol/platform/process.h"

namespace caliper_host {

namespace fs = std::filesystem;

namespace {

std::string pad_right(const std::string& s, size_t width) {
    return s + std::string(width > s.size() ? width - s.size() : 0, ' ');
}

std::string resolve_runtime_dir_for_demos(const std::string& override_runtime_dir) {
    if (!override_runtime_dir.empty()) return override_runtime_dir;
    return caliper::managed_runtime_dir();
}

bool all_downloads_eager(const DemoSpec& demo) {
    if (demo.downloads.empty()) return false;
    for (const DemoDownloadSpec& dl : demo.downloads) {
        if (dl.kind != "file" && dl.kind != "huggingface") return false;
    }
    return true;
}

class DemoDownloads {
public:
    DemoDownloads(const DemoSpec& spec, const fs::path& folder, bool downloaded)
        : demo(spec), demo_dir(folder), models_downloaded(downloaded) {}

    bool run(const DemoEnvironment& environment, const DemoInstallOptions& opts, std::ostream& out, std::ostream& err);
    bool complete() const { return models_downloaded; }

private:
    bool transfer(const DemoEnvironment& environment, const DemoInstallOptions& opts, std::ostream& out, std::ostream& err);

    const DemoSpec& demo;
    fs::path demo_dir;
    bool models_downloaded;
};

bool DemoDownloads::run(const DemoEnvironment& environment, const DemoInstallOptions& opts,
                        std::ostream& out, std::ostream& err) {
    if (!opts.no_models && !demo.downloads.empty()) {
        if (!transfer(environment, opts, out, err)) return false;
    }
    if (demo_cancelled(opts)) {
        err << "caliper: cancelled\n";
        return false;
    }
    if (!opts.no_models && all_downloads_eager(demo)) models_downloaded = true;
    return true;
}

bool DemoDownloads::transfer(const DemoEnvironment& environment, const DemoInstallOptions& opts,
                             std::ostream& out, std::ostream& err) {
    const fs::path repo_dir = demo_dir / "repo";
    const fs::path models_dir = demo_dir / "models";
    const auto uv_env = environment.variables();

    for (const DemoDownloadSpec& dl : demo.downloads) {
        if (demo_cancelled(opts)) {
            err << "caliper: cancelled\n";
            return false;
        }
        if (!is_safe_demo_subpath(dl.id)) {
            err << "caliper: invalid download id '" << dl.id << "' in demo '" << demo.id << "'\n";
            return false;
        }
        if (dl.kind == "diffusers" || dl.kind == "torchvision") {
            // Downloaded on first run into HF_HOME / TORCH_HOME under <demo_dir>/models/.
            continue;
        }
        emit_progress(opts, "Downloading " + (dl.title.empty() ? dl.id : dl.title) + "...");
        const fs::path dst = models_dir / dl.id;
        std::error_code ec;
        if (dl.kind == "file") {
            if (!is_safe_demo_subpath(dl.source_repo)) {
                err << "caliper: invalid file download path '" << dl.source_repo << "' in demo '" << demo.id << "'\n";
                return false;
            }
            const fs::path src = repo_dir / dl.source_repo;
            if (!fs::exists(src, ec)) {
                err << "caliper: demo '" << demo.id << "' download file missing: " << src.string() << "\n";
                return false;
            }
            fs::create_directories(dst.parent_path(), ec);
            if (ec) {
                err << "caliper: could not create model directory " << dst.parent_path().string()
                    << ": " << ec.message() << "\n";
                return false;
            }
            if (fs::is_directory(src, ec)) {
                fs::remove_all(dst, ec);
                ec.clear();
                fs::copy(src, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
            } else {
                fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
            }
            if (ec) {
                err << "caliper: could not copy model file " << src.string() << " to " << dst.string()
                    << ": " << ec.message() << "\n";
                return false;
            }
        } else if (dl.kind == "huggingface") {
            fs::create_directories(dst, ec);
            if (ec) {
                err << "caliper: could not create model directory " << dst.string() << ": " << ec.message() << "\n";
                return false;
            }
            static const char kHfCode[] =
                "from huggingface_hub import snapshot_download; import sys; "
                "snapshot_download(repo_id=sys.argv[1], local_dir=sys.argv[2])";
            std::string captured;
            const int rc = tool_runner()->run_demo_tool(
                {environment.python().string(), "-c", kHfCode, dl.source_repo, dst.string()},
                repo_dir.string(),
                uv_env,
                {},
                opts,
                out,
                err,
                &captured);
            if (rc != 0) {
                if (demo_cancelled(opts)) return false;
                if (opts.json_output && !captured.empty()) err << captured;
                err << "caliper: failed to download Hugging Face repo '" << dl.source_repo
                    << "' for demo '" << demo.id << "'\n";
                return false;
            }
        } else {
            err << "caliper: unsupported download kind '" << dl.kind << "' in demo '" << demo.id << "'\n";
            return false;
        }
    }
    return true;
}

bool update_single_demo(const DemoStatus& st,
                        const std::string& runtime_dir,
                        const std::string& git_exe,
                        const std::string& uv_exe,
                        const std::string& managed_python,
                        const std::string& bundled_wheel,
                        const DemoInstallOptions& opts,
                        std::ostream& out,
                        std::ostream& err,
                        caliper_net::Json* json_item_out) {
    if (demo_cancelled(opts)) {
        err << "caliper: cancelled\n";
        return false;
    }
    const DemoSpec& demo = st.spec;
    std::string ver_err;
    if (!check_caliper_min(demo, opts.host_version, &ver_err)) {
        err << "caliper: " << ver_err << "\n";
        return false;
    }
    if (demo.repository.empty() || demo.commit.empty()) {
        err << "caliper: demo '" << demo.id << "' is missing repository or commit pin\n";
        return false;
    }

    const fs::path demo_dir(st.demo_dir);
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

    std::error_code ec;
    fs::create_directories(demo_dir / "models" / "hf", ec);
    fs::create_directories(demo_dir / "models" / "torch", ec);
    if (ec) {
        err << "caliper: cannot prepare demo folders in " << demo_dir.string() << ": " << ec.message() << "\n";
        return false;
    }

    DemoCheckout checkout(git_exe, demo_dir);
    if (!checkout.prepare(DemoCheckout::Mode::Update, demo, opts, out, err)) return false;
    const auto& actual_commit = checkout.revision();
    if (!fs::is_regular_file(environment.python(), ec)) {
        emit_progress(opts, "Creating Python environment...");
        if (!environment.create(demo, opts, out, err)) return false;
    }
    if (!environment.install_packages(demo, opts, out, err)) return false;

    DemoDownloads downloads(demo, demo_dir, prev.models_downloaded);
    if (!downloads.run(environment, opts, out, err)) return false;
    const bool models_downloaded = downloads.complete();

    std::string write_err;
    if (!DemoReceipt::write(demo_dir, demo, actual_commit, combined_licenses, models_downloaded, &write_err)) {
        err << "caliper: " << write_err << "\n";
        return false;
    }

    if (json_item_out) {
        using caliper_net::Json;
        Json item = Json::object();
        item.set("id", demo.id);
        item.set("status", "installed");
        item.set("installed_commit", actual_commit);
        item.set("pinned_commit", demo.commit);
        item.set("demo_dir", demo_dir.string());
        item.set("models_downloaded", models_downloaded);
        item.set("hf_home", (demo_dir / "models" / "hf").string());
        item.set("torch_home", (demo_dir / "models" / "torch").string());
        *json_item_out = std::move(item);
    } else if (!opts.json_output) {
        out << "updated demo " << demo.id << " to " << actual_commit << " in " << demo_dir.string() << "\n";
    }
    return true;
}


caliper_net::Json demo_status_to_json(const DemoStatus& st) {
    using caliper_net::Json;
    Json item = Json::object();
    item.set("id", st.spec.id);
    item.set("example_id", st.spec.example_id);
    item.set("title", st.spec.title);
    item.set("kind", st.spec.kind);
    item.set("status", demo_status_word(st.status));
    item.set("summary", st.spec.summary);
    item.set("bundled_path", st.spec.bundled_path);
    item.set("repository", st.spec.repository);
    item.set("pinned_commit", st.spec.commit);
    item.set("installed_commit", st.installed_commit);
    item.set("caliper_min", st.spec.caliper_min);
    item.set("python_version", st.spec.python_version);
    item.set("license", st.spec.license);
    Json lics = Json::array();
    for (const std::string& lic : st.combined_licenses) lics.push(lic);
    item.set("licenses", std::move(lics));
    item.set("download_bytes", st.total_download_bytes);
    item.set("size_estimate", st.any_size_estimate);
    item.set("size", format_demo_size(st.total_download_bytes, st.any_size_estimate));
    Json feats = Json::array();
    for (const std::string& f : st.spec.python_features) feats.push(f);
    item.set("python_features", std::move(feats));
    item.set("features_installed", st.features_installed);
    item.set("demo_dir", st.demo_dir);
    item.set("models_downloaded", st.models_downloaded);
    Json dls = Json::array();
    for (const DemoDownloadSpec& dl : st.spec.downloads) {
        Json dj = Json::object();
        dj.set("id", dl.id);
        dj.set("title", dl.title);
        dj.set("kind", dl.kind);
        dj.set("source_repo", dl.source_repo);
        dj.set("approximate_bytes", dl.approximate_bytes);
        dj.set("estimate", dl.estimate);
        dj.set("size_source", dl.size_source);
        dj.set("license", dl.license);
        dj.set("gated", dl.gated);
        dls.push(std::move(dj));
    }
    item.set("downloads", std::move(dls));
    return item;
}

}  // namespace

const char* demo_status_word(DemoInstallStatus status) {
    switch (status) {
        case DemoInstallStatus::BuiltIn: return "built in";
        case DemoInstallStatus::NotInstalled: return "not installed";
        case DemoInstallStatus::Installed: return "installed";
        case DemoInstallStatus::UpdateAvailable: return "update available";
    }
    return "not installed";
}

std::string format_demo_size(std::uint64_t bytes, bool estimate) {
    if (bytes == 0) return "0 B";
    const std::string prefix = estimate ? "~" : "";
    if (bytes < 1000ULL) {
        return prefix + std::to_string(bytes) + " B";
    }
    static const char* const kUnits[] = {"KB", "MB", "GB", "TB"};
    double value = static_cast<double>(bytes) / 1000.0;
    size_t unit = 0;
    while (unit + 1 < 4 && value >= 999.95) {
        value /= 1000.0;
        ++unit;
    }
    char buf[64];
    if (value >= 99.95) {
        const long long rounded = static_cast<long long>(std::llround(value));
        std::snprintf(buf, sizeof(buf), "%lld %s", rounded, kUnits[unit]);
    } else {
        const long long tenths = static_cast<long long>(std::llround(value * 10.0));
        if (tenths % 10 == 0) {
            std::snprintf(buf, sizeof(buf), "%lld %s", tenths / 10, kUnits[unit]);
        } else {
            std::snprintf(buf, sizeof(buf), "%lld.%lld %s", tenths / 10, tenths % 10, kUnits[unit]);
        }
    }
    return prefix + std::string(buf);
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

int install_demo(const std::string& id_or_example_id,
                 const DemoInstallOptions& opts,
                 std::ostream& out,
                 std::ostream& err) {
    if (!require_tools("caliper demo", err)) return 1;
    std::vector<DemoSpec> catalog;
    std::string cat_err;
    if (!load_demo_catalog(&catalog, nullptr, &cat_err, opts.override_catalog_path)) {
        err << "caliper: " << cat_err << "\n";
        return 1;
    }

    const DemoSpec* demo_ptr = find_demo_by_id(catalog, id_or_example_id);
    if (!demo_ptr) {
        err << "caliper: unknown demo: " << id_or_example_id << "\n";
        return 1;
    }
    const DemoSpec& demo = *demo_ptr;

    if (demo.kind == "built in") {
        err << "caliper: demo '" << demo.id
            << "' is built into Caliper App; run 'caliper setup examples' for its Python dependencies\n";
        return 1;
    }

    std::string ver_err;
    if (!check_caliper_min(demo, opts.host_version, &ver_err)) {
        err << "caliper: " << ver_err << "\n";
        return 1;
    }

    if (demo.repository.empty() || demo.commit.empty()) {
        err << "caliper: demo '" << demo.id << "' is missing repository or commit pin\n";
        return 1;
    }

    const std::string runtime_dir = resolve_runtime_dir_for_demos(opts.override_runtime_dir);
    if (runtime_dir.empty()) {
        err << "caliper: runtime folder is unknown (set " << caliper_env::kDataDir << ")\n";
        return 1;
    }

    const fs::path runtime_path(runtime_dir);
    const fs::path demos_root = runtime_path / "demos";
    const fs::path demo_dir = demos_root / demo.id;
    std::error_code ec;
    if (fs::exists(demo_dir, ec) || fs::is_symlink(demo_dir, ec)) {
        err << "caliper: demo '" << demo.id << "' already exists in " << demo_dir.string()
            << "; run 'caliper demo update " << demo.id << "' or 'caliper demo remove " << demo.id << "'\n";
        return 1;
    }

    const std::vector<std::string> combined_licenses = compute_combined_licenses(demo);
    if (!check_or_prompt_licenses(demo, combined_licenses, opts, out, err)) {
        return 1;
    }

    const std::string git_exe = find_git_executable();
    if (git_exe.empty()) {
        err << "caliper: git was not found on PATH\n";
        return 1;
    }
    const std::string uv_exe = find_setup_uv(runtime_dir, std::getenv("PATH"));
    if (uv_exe.empty()) {
        err << "caliper: uv was not found in the runtime folder or on PATH\n";
        return 1;
    }
    const std::string managed_python = find_managed_python_for_runtime(opts.override_runtime_dir, runtime_dir);
    const std::string bundled_wheel = find_bundled_wheel(caliper::bundle_resources_dir(), runtime_dir);

    const bool created_runtime_root = !fs::exists(runtime_path, ec);
    struct FreshInstallCleanup {
        fs::path demo_dir;
        fs::path demos_root;
        fs::path runtime_path;
        bool created_runtime_root = false;
        bool armed = true;
        ~FreshInstallCleanup() {
            if (!armed) return;
            std::error_code rm_ec;
            fs::remove_all(demo_dir, rm_ec);
            rm_ec.clear();
            if (fs::is_directory(demos_root, rm_ec) && fs::is_empty(demos_root, rm_ec)) {
                fs::remove(demos_root, rm_ec);
            }
            rm_ec.clear();
            if (created_runtime_root && fs::is_directory(runtime_path, rm_ec) && fs::is_empty(runtime_path, rm_ec)) {
                fs::remove(runtime_path, rm_ec);
            }
        }
    } cleanup{demo_dir, demos_root, runtime_path, created_runtime_root, true};

    fs::create_directories(demo_dir / "models" / "hf", ec);
    if (!ec) fs::create_directories(demo_dir / "models" / "torch", ec);
    if (ec) {
        err << "caliper: could not create " << demo_dir.string() << ": " << ec.message() << "\n";
        return 1;
    }

    DemoCheckout checkout(git_exe, demo_dir);
    if (!checkout.prepare(DemoCheckout::Mode::Install, demo, opts, out, err)) return 1;
    const auto& actual_commit = checkout.revision();
    const DemoEnvironment environment(demo_dir, runtime_dir, uv_exe, managed_python, bundled_wheel);
    emit_progress(opts, "Creating Python environment...");
    if (!environment.create(demo, opts, out, err)) return 1;
    if (!environment.install_packages(demo, opts, out, err)) return 1;

    DemoDownloads downloads(demo, demo_dir, false);
    if (!downloads.run(environment, opts, out, err)) return 1;
    const bool models_downloaded = downloads.complete();

    std::string write_err;
    if (!DemoReceipt::write(demo_dir, demo, actual_commit, combined_licenses, models_downloaded, &write_err)) {
        err << "caliper: " << write_err << "\n";
        return 1;
    }

    cleanup.armed = false;

    if (opts.json_output) {
        using caliper_net::Json;
        Json j = Json::object();
        j.set("action", "install");
        j.set("id", demo.id);
        j.set("status", "installed");
        j.set("installed_commit", actual_commit);
        j.set("pinned_commit", demo.commit);
        j.set("demo_dir", demo_dir.string());
        j.set("models_downloaded", models_downloaded);
        j.set("hf_home", (demo_dir / "models" / "hf").string());
        j.set("torch_home", (demo_dir / "models" / "torch").string());
        out << j.dump() << "\n";
    } else {
        out << "installed demo " << demo.id << " at " << actual_commit << " in " << demo_dir.string() << "\n";
    }
    return 0;
}

int update_demos(const std::string& optional_id_or_example_id,
                 const DemoInstallOptions& opts,
                 std::ostream& out,
                 std::ostream& err) {
    if (!require_tools("caliper demo", err)) return 1;
    std::string probe_err;
    const SetupEnvironmentState empty_setup;
    const DemoCatalogState catalog_state =
        probe_demos(opts.override_runtime_dir, opts.override_catalog_path, &empty_setup, &probe_err);
    if (!probe_err.empty()) {
        err << "caliper: " << probe_err << "\n";
        return 1;
    }

    const std::string runtime_dir = catalog_state.runtime_dir;
    if (runtime_dir.empty()) {
        err << "caliper: runtime folder is unknown (set " << caliper_env::kDataDir << ")\n";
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
            err << "caliper: unknown demo: " << optional_id_or_example_id << "\n";
            return 1;
        }
        if (target->spec.kind == "built in") {
            err << "caliper: demo '" << target->spec.id
                << "' is built into Caliper App and cannot be updated separately\n";
            return 1;
        }
        if (target->status == DemoInstallStatus::NotInstalled) {
            err << "caliper: demo '" << target->spec.id << "' is not installed; run 'caliper demo install "
                << target->spec.id << "' first\n";
            return 1;
        }
        if (git_exe.empty()) {
            err << "caliper: git was not found on PATH\n";
            return 1;
        }
        if (uv_exe.empty()) {
            err << "caliper: uv was not found in the runtime folder or on PATH\n";
            return 1;
        }
        caliper_net::Json item;
        if (!update_single_demo(*target, runtime_dir, git_exe, uv_exe, managed_python, bundled_wheel, opts, out, err,
                                opts.json_output ? &item : nullptr)) {
            return 1;
        }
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
        err << "caliper: git was not found on PATH\n";
        return 1;
    }
    if (uv_exe.empty()) {
        err << "caliper: uv was not found in the runtime folder or on PATH\n";
        return 1;
    }

    caliper_net::Json updated_arr = caliper_net::Json::array();
    for (const DemoStatus* target : pending) {
        caliper_net::Json item;
        if (!update_single_demo(*target, runtime_dir, git_exe, uv_exe, managed_python, bundled_wheel, opts, out, err,
                                opts.json_output ? &item : nullptr)) {
            return 1;
        }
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

int remove_demo(const std::string& id_or_example_id,
                const DemoInstallOptions& opts,
                std::ostream& out,
                std::ostream& err) {
    if (!require_tools("caliper demo", err)) return 1;
    std::vector<DemoSpec> catalog;
    std::string cat_err;
    if (!load_demo_catalog(&catalog, nullptr, &cat_err, opts.override_catalog_path)) {
        err << "caliper: " << cat_err << "\n";
        return 1;
    }

    const DemoSpec* demo_ptr = find_demo_by_id(catalog, id_or_example_id);
    if (!demo_ptr) {
        err << "caliper: unknown demo: " << id_or_example_id << "\n";
        return 1;
    }
    const DemoSpec& demo = *demo_ptr;
    if (demo.kind == "built in") {
        err << "caliper: demo '" << demo.id << "' is built into Caliper App and cannot be removed\n";
        return 1;
    }

    const std::string runtime_dir = resolve_runtime_dir_for_demos(opts.override_runtime_dir);
    if (runtime_dir.empty()) {
        err << "caliper: demo '" << demo.id << "' is not installed\n";
        return 1;
    }

    const fs::path demos_root = fs::path(runtime_dir) / "demos";
    const fs::path demo_dir = demos_root / demo.id;
    std::error_code ec;
    if (!fs::exists(demo_dir, ec) && !fs::is_symlink(demo_dir, ec)) {
        err << "caliper: demo '" << demo.id << "' is not installed\n";
        return 1;
    }

    emit_progress(opts, "Removing " + demo.title + "...");
    fs::remove_all(demo_dir, ec);
    if (ec) {
        err << "caliper: could not remove " << demo_dir.string() << ": " << ec.message() << "\n";
        return 1;
    }
    ec.clear();
    if (fs::is_directory(demos_root, ec) && fs::is_empty(demos_root, ec)) {
        fs::remove(demos_root, ec);
    }

    if (opts.json_output) {
        using caliper_net::Json;
        Json j = Json::object();
        j.set("action", "remove");
        j.set("id", demo.id);
        j.set("status", "not installed");
        j.set("demo_dir", demo_dir.string());
        out << j.dump() << "\n";
    } else {
        out << "removed demo " << demo.id << " from " << demo_dir.string() << "\n";
    }
    return 0;
}

int run_demo(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err) {
    if (!require_tools("caliper demo", err)) return 1;
    const std::string action = cl.operands.empty() ? std::string("list") : cl.operands[0];

    if (action == "list") {
        std::string probe_err;
        const DemoCatalogState state =
            probe_demos(ctx.setup_runtime_dir, ctx.demo_catalog_path, nullptr, &probe_err);
        if (!probe_err.empty()) {
            err << "caliper: " << probe_err << "\n";
            return 1;
        }
        if (cl.demo_json) {
            using caliper_net::Json;
            Json j = Json::object();
            j.set("demos_dir", state.demos_dir);
            Json arr = Json::array();
            for (const DemoStatus& st : state.demos) {
                arr.push(demo_status_to_json(st));
            }
            j.set("demos", std::move(arr));
            out << j.dump() << "\n";
            return 0;
        }
        if (state.demos.empty()) {
            out << "no demos available\n";
            return 0;
        }

        struct Row {
            std::string id;
            std::string kind;
            std::string status;
            std::string size;
            std::string license;
            std::string title;
        };
        std::vector<Row> rows;
        rows.reserve(state.demos.size());
        size_t w_id = std::strlen("id");
        size_t w_kind = std::strlen("kind");
        size_t w_status = std::strlen("status");
        size_t w_size = std::strlen("size");
        size_t w_lic = std::strlen("license");
        for (const DemoStatus& st : state.demos) {
            Row r;
            r.id = st.spec.id;
            r.kind = st.spec.kind;
            r.status = demo_status_word(st.status);
            r.size = format_demo_size(st.total_download_bytes, st.any_size_estimate);
            r.license = st.combined_licenses.empty() ? "-" : join_demo_strings(st.combined_licenses, ", ");
            r.title = st.spec.title;
            w_id = std::max(w_id, r.id.size());
            w_kind = std::max(w_kind, r.kind.size());
            w_status = std::max(w_status, r.status.size());
            w_size = std::max(w_size, r.size.size());
            w_lic = std::max(w_lic, r.license.size());
            rows.push_back(std::move(r));
        }

        out << pad_right("id", w_id) << "  "
            << pad_right("kind", w_kind) << "  "
            << pad_right("status", w_status) << "  "
            << pad_right("size", w_size) << "  "
            << pad_right("license", w_lic) << "  "
            << "title\n";
        for (const Row& r : rows) {
            out << pad_right(r.id, w_id) << "  "
                << pad_right(r.kind, w_kind) << "  "
                << pad_right(r.status, w_status) << "  "
                << pad_right(r.size, w_size) << "  "
                << pad_right(r.license, w_lic) << "  "
                << r.title << "\n";
        }
        return 0;
    }

    DemoInstallOptions opts;
    opts.accept_license = cl.demo_accept_license;
    opts.no_models = cl.demo_no_models;
    opts.json_output = cl.demo_json;
    opts.override_runtime_dir = ctx.setup_runtime_dir;
    opts.override_catalog_path = ctx.demo_catalog_path;
    opts.exe_dir = ctx.exe_dir;
    opts.host_version = ctx.caps.version;
    opts.input = ctx.input;
    opts.input_is_tty = ctx.input_is_tty;

    if (action == "install") {
        return install_demo(cl.operands[1], opts, out, err);
    }
    if (action == "update") {
        const std::string target = cl.operands.size() > 1 ? cl.operands[1] : std::string();
        return update_demos(target, opts, out, err);
    }
    if (action == "remove") {
        return remove_demo(cl.operands[1], opts, out, err);
    }

    err << "caliper: unknown demo action: " << action << "\n";
    return 2;
}

}  // namespace caliper_host
