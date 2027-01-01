// A new installation owns its directory until the installer writes the receipt.
#include "cli/demo_folder.h"

#include "cli/cli_demo.h"
#include "cli/demo_catalog.h"
#include "cli/demo_install.h"
#include "cli/demo_status.h"
#include "cli/platform/tools.h"
#include "core/workspace/workspace_files.h"
#include "protocol/base/app_paths.h"
#include "protocol/net/json.h"

#include <filesystem>
#include <map>
#include <ostream>
#include <string>
#include <system_error>
#include <vector>

namespace caliper_host {

namespace fs = std::filesystem;

namespace {

void remove_empty_folder(const fs::path& path) {
    std::error_code ec;
    if (fs::is_directory(path, ec) && fs::is_empty(path, ec)) fs::remove(path, ec);
}

std::error_code prepare_model_folders(const fs::path& demo_dir) {
    std::error_code ec;
    for (const char* name : {"hf", "torch"}) {
        fs::create_directories(demo_dir / "models" / name, ec);
        if (ec) break;  // A successful call would clear the previous error.
    }
    return ec;
}

}  // namespace

DemoFolder::DemoFolder(const fs::path& runtime, const DemoSpec& spec)
    : demo(spec), runtime_path(runtime), demos_root(runtime / "demos"), demo_dir(demos_root / spec.id) {}

DemoFolder::~DemoFolder() {
    if (!rollback) return;
    std::error_code ec;
    fs::remove_all(demo_dir, ec);
    remove_empty_folder(demos_root);
    if (created_runtime_root) remove_empty_folder(runtime_path);
}

bool DemoFolder::exists() const {
    std::error_code ec;
    return fs::exists(demo_dir, ec) || fs::is_symlink(demo_dir, ec);
}

bool DemoFolder::prepare_install(std::ostream& err) {
    std::error_code ec;
    created_runtime_root = !fs::exists(runtime_path, ec);
    rollback = true;
    ec = prepare_model_folders(demo_dir);
    if (ec) err << kDemoErrorPrefix << "could not create " << demo_dir.string() << ": " << ec.message() << "\n";
    return !ec;
}

void DemoFolder::keep_installation() {
    rollback = false;
}

bool DemoFolder::prepare_update(std::ostream& err) const {
    // An update works in place. It never takes ownership of the existing tree.
    const std::error_code ec = prepare_model_folders(demo_dir);
    if (ec) err << kDemoErrorPrefix << "cannot prepare demo folders in " << demo_dir.string() << ": "
            << ec.message() << "\n";
    return !ec;
}

int DemoFolder::remove(const DemoInstallOptions& opts, std::ostream& out, std::ostream& err) const {
    std::error_code ec;
    if (!fs::exists(demo_dir, ec) && !fs::is_symlink(demo_dir, ec)) {
        err << kDemoErrorPrefix << "demo '" << demo.id << "' is not installed\n";
        return 1;
    }

    // The runtime and app data can share a workspace. Lock each existing
    // checkpoint once and keep the handles until removal ends.
    const auto app_workspace = fs::path(caliper::demo_workspaces_root()) / demo.id / "workspace";
    std::map<fs::path, caliper_workspace::WorkspaceLock> locks;
    for (const auto& workspace : {demo_dir, demo_dir / "workspace", app_workspace}) {
        if (fs::exists(workspace / "session/.caliper-files.lock", ec)) {
            const auto root = fs::canonical(workspace, ec);
            if (!ec) locks.try_emplace(root, root, ec, "session", false);
        }
        if (ec == std::errc::resource_unavailable_try_again) {
            err << kDemoErrorPrefix << "an app has demo '" << demo.id << "' open\n";
            return 1;
        }
        if (ec) {
            err << kDemoErrorPrefix << "could not check " << workspace.string() << ": " << ec.message() << "\n";
            return 1;
        }
    }

    emit_progress(opts, "Removing " + demo.title + "...");
    fs::remove_all(demo_dir, ec);
    if (ec) {
        err << kDemoErrorPrefix << "could not remove " << demo_dir.string() << ": " << ec.message() << "\n";
        return 1;
    }
    remove_empty_folder(demos_root);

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

int remove_demo(const std::string& id_or_example_id,
                const DemoInstallOptions& opts,
                std::ostream& out,
                std::ostream& err) {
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
        err << kDemoErrorPrefix << "demo '" << demo.id << "' is built into Caliper App and cannot be removed\n";
        return 1;
    }

    const std::string runtime_dir = resolve_runtime_dir_for_demos(opts.override_runtime_dir);
    if (runtime_dir.empty()) {
        err << kDemoErrorPrefix << "demo '" << demo.id << "' is not installed\n";
        return 1;
    }

    return DemoFolder(runtime_dir, demo).remove(opts, out, err);
}

}  // namespace caliper_host
