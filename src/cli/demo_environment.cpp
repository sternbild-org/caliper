// The demo environment selects the interpreter and installs the packages for one demo.
#include "cli/demo_environment.h"

#include "cli/demo_install.h"
#include "cli/demo_requirements.h"
#include "cli/platform/tools.h"
#include "protocol/base/app_paths.h"
#include "protocol/platform/paths.h"

#include <cstdlib>

namespace caliper_host {

namespace fs = std::filesystem;

namespace {

std::string find_caliper_source_root(const std::string& exe_dir) {
    const std::string start = exe_dir.empty() ? caliper::executable_dir() : exe_dir;
    if (start.empty()) return {};
    fs::path cur(start);
    for (int depth = 0; depth <= 3 && !cur.empty(); ++depth) {
        const fs::path pyproject = cur / "pyproject.toml";
        std::error_code ec;
        if (fs::is_regular_file(pyproject, ec)) {
            std::string text;
            if (read_demo_file(pyproject, &text, nullptr) &&
                text.find("name = \"caliper\"") != std::string::npos) {
                return cur.string();
            }
        }
        const fs::path parent = cur.parent_path();
        if (parent == cur) break;
        cur = parent;
    }
    return {};
}

std::string build_caliper_package_spec(const std::string& bundled_wheel,
                                       const std::string& exe_dir,
                                       const std::vector<std::string>& python_features) {
    std::string base = bundled_wheel;
    if (base.empty()) {
        base = find_caliper_source_root(exe_dir);
    }
    if (base.empty()) return {};
    if (!python_features.empty()) {
        base += "[" + join_demo_strings(python_features, ",") + "]";
    }
    return base;
}

}  // namespace

std::string find_managed_python_for_runtime(const std::string& override_runtime_dir,
                                            const std::string& runtime_dir) {
    if (runtime_dir.empty()) return {};
    if (!override_runtime_dir.empty()) {
        const fs::path py = fs::path(runtime_dir) / "venv" / caliper::platform::venv_python();
        std::error_code ec;
        return fs::is_regular_file(py, ec) ? py.string() : std::string();
    }
    return caliper::managed_python_executable();
}

std::vector<std::pair<std::string, std::string>> DemoEnvironment::variables() const {
    std::vector<std::pair<std::string, std::string>> env;
    const char* existing_py_dir = std::getenv("UV_PYTHON_INSTALL_DIR");
    if ((!existing_py_dir || !*existing_py_dir) && !runtime_dir.empty()) {
        env.emplace_back("UV_PYTHON_INSTALL_DIR", (fs::path(runtime_dir) / "python").string());
    }
    env.emplace_back("HF_HOME", (demo_dir / "models" / "hf").string());
    env.emplace_back("TORCH_HOME", (demo_dir / "models" / "torch").string());
    return env;
}

bool DemoEnvironment::create(const DemoSpec& demo, const DemoInstallOptions& opts,
                             std::ostream& out, std::ostream& err) const {
    std::error_code ec;
    std::string captured;
    const std::string requested_py = demo.python_version.empty() ? std::string("3.12") : demo.python_version;
    const std::string py_arg =
        (!managed_python.empty() && requested_py == "3.12") ? managed_python : requested_py;
    const int venv_rc = tool_runner()->run_demo_tool(
        {uv_exe, "venv", "--python", py_arg, venv_dir.string()},
        "",
        variables(),
        {},
        opts,
        out,
        err,
        &captured);
    if (venv_rc != 0 || !fs::is_regular_file(demo_python, ec)) {
        if (demo_cancelled(opts)) return false;
        if (opts.json_output && !captured.empty()) err << captured;
        err << kDemoErrorPrefix << "uv venv failed for demo '" << demo.id << "'\n";
        return false;
    }
    return true;
}

bool DemoEnvironment::install_packages(const DemoSpec& demo, const DemoInstallOptions& opts,
                                       std::ostream& out, std::ostream& err) const {
    if (demo_cancelled(opts)) {
        err << kDemoErrorPrefix << "cancelled\n";
        return false;
    }
    // uv does not compile bytecode by default; pip does. The app starts its agents with
    // PYTHONDONTWRITEBYTECODE, so without this option they import these packages from source at every start.
    const std::vector<std::string> pip_prefix = {uv_exe, "pip", "install", "--python", demo_python.string(),
                                                 "--compile-bytecode"};
    std::vector<std::string> pip_argv = pip_prefix;
    const std::string caliper_spec = build_caliper_package_spec(bundled_wheel, opts.exe_dir, demo.python_features);
    if (!caliper_spec.empty()) {
        pip_argv.push_back(caliper_spec);
    }
    for (const std::string& arg : demo.install_args) {
        pip_argv.push_back(arg);
    }
    if (pip_argv.size() == pip_prefix.size()) {
        // Nothing to install.
        return true;
    }
    emit_progress(opts, "Installing packages for " + demo.title + "...");
    const auto uv_env = variables();
    std::string captured;
    const int rc = tool_runner()->run_demo_tool(
        pip_argv,
        (demo_dir / "repo").string(),
        uv_env,
        {},
        opts,
        out,
        err,
        &captured);
    if (rc != 0) {
        if (demo_cancelled(opts)) return false;
        if (opts.json_output && !captured.empty()) err << captured;
        err << kDemoErrorPrefix << "uv pip install failed for demo '" << demo.id << "' with exit status " << rc << "\n";
        return false;
    }
    return true;
}

}  // namespace caliper_host
