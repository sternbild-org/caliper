// cli_setup.cpp: platform-neutral feature catalog and setup driver for
// `caliper setup` and the app settings surface.
#include "cli/cli_setup.h"

#include "protocol/base/app_paths.h"
#include "cli/cli.h"
#include "protocol/net/json.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <set>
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

const SetupFeatureSpec* find_feature_by_id(const std::string& id) {
    for (const SetupFeatureSpec& f : setup_features()) {
        if (f.id == id) return &f;
    }
    return nullptr;
}

bool is_caliper_wheel_name(const std::string& name) {
    static const std::string kPrefix = "caliper-";
    static const std::string kSuffix = ".whl";
    return name.size() > kPrefix.size() + kSuffix.size() &&
           name.rfind(kPrefix, 0) == 0 &&
           name.compare(name.size() - kSuffix.size(), kSuffix.size(), kSuffix) == 0;
}

std::string shorten_home_path(const std::string& path, const std::string& home_dir) {
    if (path.empty() || home_dir.empty()) return path;
    std::string home = home_dir;
    while (home.size() > 1 && (home.back() == '/' || home.back() == '\\')) {
        home.pop_back();
    }
    if (home.empty() || home == "/" || home == "\\") return path;
    if (path == home) return "~";
    if (path.size() > home.size() && path.compare(0, home.size(), home) == 0 &&
        (path[home.size()] == '/' || path[home.size()] == '\\')) {
        return "~" + path.substr(home.size());
    }
    return path;
}

SetupEnvironmentState resolve_setup_state(const std::string& override_runtime_dir) {
    SetupEnvironmentState state;
    for (const SetupFeatureSpec& f : setup_features()) {
        SetupFeatureStatus st;
        st.id = f.id;
        st.title = f.title;
        st.summary = f.summary;
        st.installed = false;
        state.features.push_back(std::move(st));
    }

    if (!override_runtime_dir.empty()) {
        state.runtime_dir = override_runtime_dir;
        const fs::path py = fs::path(state.runtime_dir) / "venv" / caliper::platform::venv_python();
        std::error_code ec;
        if (fs::is_regular_file(py, ec)) {
            state.python_exe = py.string();
            state.has_python = true;
        }
    } else {
        state.runtime_dir = caliper::managed_runtime_dir();
        state.python_exe = caliper::managed_python_executable();
        state.has_python = !state.python_exe.empty();
    }

    state.uv_exe = find_setup_uv(state.runtime_dir, std::getenv("PATH"));
    state.bundled_wheel = find_bundled_wheel(caliper::bundle_resources_dir(), state.runtime_dir);
    return state;
}

bool parse_probe_json(const std::string& raw, caliper_net::Json* out) {
    std::string parse_err;
    if (caliper_net::Json::parse(raw.data(), raw.size(), out, &parse_err) && out->is_object()) {
        return true;
    }
    // Fall back to the last non-empty line in case a module emitted startup output.
    size_t end = raw.size();
    while (end > 0 && (raw[end - 1] == '\n' || raw[end - 1] == '\r' || raw[end - 1] == ' ' ||
                       raw[end - 1] == '\t')) {
        --end;
    }
    if (end == 0) return false;
    const size_t nl = raw.rfind('\n', end - 1);
    const size_t start = (nl == std::string::npos) ? 0 : (nl + 1);
    return caliper_net::Json::parse(raw.data() + start, end - start, out, &parse_err) &&
           out->is_object();
}

std::string pad_right(const std::string& s, size_t width) {
    return s + std::string(width > s.size() ? width - s.size() : 0, ' ');
}

}  // namespace

const std::vector<SetupFeatureSpec>& setup_features() {
    static const std::vector<SetupFeatureSpec> kFeatures = {
        {
            "torch",
            "PyTorch",
            "PyTorch tensor streaming and model hooks",
            {"torch"},
            {"torch>=2.15.0"},
            {"torch"},
        },
        {
            "examples",
            "Examples",
            "PyTorch and torchvision for shipped training examples",
            {"torch", "torchvision", "caliper.finish"},
            {"torch>=2.15.0", "torchvision"},
            {"torch", "torchvision"},
        },
        {
            "interp",
            "Interpretability",
            "TransformerLens, SAELens, nnsight, and circuit-tracer",
            {"torch", "transformers", "transformer_lens", "sae_lens", "nnsight", "circuit_tracer"},
            {
                "torch>=2.15.0",
                "safetensors",
                "psutil",
                "datasets",
                "transformers>=5.24.1,<5.25.0",
                "transformer-lens==3.9.0",
                "sae-lens==6.56.5",
                "nnsight==0.8.4",
                "circuit-tracer @ git+https://github.com/decoderesearch/circuit-tracer.git@82996f144b3371ae858ea5713590d004c218f0c2",
            },
            {
                "torch",
                "safetensors",
                "psutil",
                "datasets",
                "transformers",
                "transformer-lens",
                "sae-lens",
                "nnsight",
                "circuit-tracer",
            },
        },
        {
            "notebook",
            "Notebook Widgets",
            "Interactive Jupyter and notebook widgets",
            {"anywidget"},
            {"anywidget"},
            {"anywidget"},
        },
    };
    return kFeatures;
}

std::string find_setup_uv(const std::string& runtime_dir, const char* path_env) {
    const char sep = caliper::platform::path_list_separator();
    const auto name = program_name("uv");
    if (!runtime_dir.empty()) {
        const fs::path bundled = fs::path(runtime_dir) / "bin" / name;
        if (is_program(bundled)) return bundled.string();
    }
    if (!path_env || !*path_env) return {};
    const std::string path(path_env);
    size_t at = 0;
    while (at <= path.size()) {
        size_t end = path.find(sep, at);
        if (end == std::string::npos) end = path.size();
        const std::string dir = path.substr(at, end - at);
        if (!dir.empty()) {
            const fs::path candidate = fs::path(dir) / name;
            if (is_program(candidate)) return candidate.string();
        }
        if (end == path.size()) break;
        at = end + 1;
    }
    return {};
}

std::string find_bundled_wheel(const std::string& resources_dir, const std::string& runtime_dir) {
    std::vector<fs::path> search_dirs;
    if (!resources_dir.empty()) search_dirs.push_back(fs::path(resources_dir) / "python");
    if (!runtime_dir.empty()) search_dirs.push_back(fs::path(runtime_dir) / "wheels");

    std::string best_name;
    std::string best_path;
    for (const fs::path& dir : search_dirs) {
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) continue;
        fs::directory_iterator it(dir, ec);
        for (const fs::directory_iterator end; !ec && it != end; it.increment(ec)) {
            std::error_code fec;
            const fs::path p = it->path();
            if (!fs::is_regular_file(p, fec) || fec) continue;
            const std::string fname = p.filename().string();
            if (!is_caliper_wheel_name(fname)) continue;
            if (best_path.empty() || fname > best_name) {
                best_name = fname;
                best_path = p.string();
            }
        }
    }
    return best_path;
}

std::string find_bundled_installer(const std::string& resources_dir) {
    if (resources_dir.empty()) return {};
    const fs::path candidate = fs::path(resources_dir) / "install.sh";
    return is_program(candidate) ? candidate.string() : std::string();
}

SetupEnvironmentState probe_setup_features(const std::string& override_runtime_dir) {
    SetupEnvironmentState state = resolve_setup_state(override_runtime_dir);
    const auto* runner = tool_runner();
    if (!runner || !state.has_python) return state;

    std::vector<std::string> modules;
    std::set<std::string> seen;
    auto add_mod = [&](const std::string& m) {
        if (seen.insert(m).second) modules.push_back(m);
    };
    add_mod("caliper");
    add_mod("caliper.agent");
    for (const SetupFeatureSpec& f : setup_features()) {
        for (const std::string& m : f.probe_modules) add_mod(m);
    }

    std::string raw;
    if (!runner->probe_python(state.python_exe, modules, &raw)) return state;

    caliper_net::Json parsed;
    if (!parse_probe_json(raw, &parsed)) return state;

    auto has_mod = [&](const std::string& m) -> bool {
        const caliper_net::Json* v = parsed.find(m);
        return v && v->is_bool() && v->as_bool();
    };
    state.has_caliper = has_mod("caliper");
    state.has_agent = has_mod("caliper.agent");

    const auto& catalog = setup_features();
    for (size_t i = 0; i < catalog.size() && i < state.features.size(); ++i) {
        bool installed = !catalog[i].probe_modules.empty();
        for (const std::string& m : catalog[i].probe_modules) {
            if (!has_mod(m)) {
                installed = false;
                break;
            }
        }
        state.features[i].installed = installed;
    }
    return state;
}

SetupEnvironmentState probe_setup_environment(const std::string& override_runtime_dir,
                                              const std::string& override_installer_script,
                                              const std::string& override_home_dir) {
    SetupEnvironmentState state = probe_setup_features(override_runtime_dir);
    if (!override_installer_script.empty()) {
        if (is_program(fs::path(override_installer_script))) {
            state.installer_script = override_installer_script;
        }
    } else {
        state.installer_script = find_bundled_installer(caliper::bundle_resources_dir());
    }

    if (!override_home_dir.empty()) {
        state.home_dir = override_home_dir;
    } else {
        const char* home = std::getenv(caliper::platform::home_variable());
        if (home && *home) state.home_dir = home;
    }

    locate_package_cli(state, override_home_dir);
    if (state.cli_layout == CliLayout::Link && !state.home_dir.empty()) {
        if (state.cli_link_path.empty()) {
            state.cli_link_path = (fs::path(state.home_dir) / ".local" / "bin" / "caliper").string();
        }
        state.profile_path = (fs::path(state.home_dir) / ".zprofile").string();
    }
    const bool needs_profile = state.cli_layout == CliLayout::Executable && !state.profile_path.empty();
    state.has_cli = !needs_profile && !state.cli_link_path.empty() && is_program(fs::path(state.cli_link_path));

    return state;
}

std::vector<std::string> build_cli_install_argv(const SetupEnvironmentState& state) {
    if (state.installer_script.empty() || (state.cli_layout == CliLayout::Executable && state.has_cli)) return {};
    return {"/bin/sh", state.installer_script, "--cli-only"};
}

std::vector<std::string> build_runtime_install_argv(const SetupEnvironmentState& state) {
    if (state.installer_script.empty()) return {};
    return {"/bin/sh", state.installer_script, "--runtime-only"};
}

std::string cli_setup_change_summary(const SetupEnvironmentState& state) {
    if (state.cli_layout == CliLayout::Executable && state.profile_path.empty()) {
        return shorten_home_path(state.cli_link_path, state.home_dir);
    }
    const std::string link = state.cli_link_path.empty()
                                 ? std::string("~/.local/bin/caliper")
                                 : shorten_home_path(state.cli_link_path, state.home_dir);
    const std::string bin_dir =
        state.cli_link_path.empty()
            ? std::string("~/.local/bin")
            : shorten_home_path(fs::path(state.cli_link_path).parent_path().string(), state.home_dir);
    const std::string profile = state.profile_path.empty()
                                    ? std::string("~/.zprofile")
                                    : shorten_home_path(state.profile_path, state.home_dir);
    const std::string change = bin_dir + " to PATH in " + profile + ".";
    if (state.cli_layout == CliLayout::Executable) return "Adds " + change;
    return "Links " + link + " to this app and adds " + change;
}

std::string runtime_setup_change_summary(const SetupEnvironmentState& state) {
    std::string venv_dir;
    if (state.runtime_dir.empty()) {
        venv_dir = "~/Library/Application Support/Caliper/venv";
    } else {
        std::string base = state.runtime_dir;
        while (base.size() > 1 && (base.back() == '/' || base.back() == '\\')) {
            base.pop_back();
        }
        const char sep = (base.find('\\') != std::string::npos && base.find('/') == std::string::npos) ? '\\' : '/';
        venv_dir = shorten_home_path(base + sep + "venv", state.home_dir);
    }
    return "Creates a Python 3.12 environment in " + venv_dir + " with Caliper Py and Caliper AI.";
}

std::vector<std::string> build_feature_install_argv(const SetupEnvironmentState& state,
                                                    const std::vector<std::string>& feature_ids) {
    std::vector<std::string> unique_ids;
    std::set<std::string> seen_ids;
    for (const std::string& id : feature_ids) {
        if (find_feature_by_id(id) && seen_ids.insert(id).second) {
            unique_ids.push_back(id);
        }
    }
    if (unique_ids.empty()) return {};

    std::vector<std::string> argv = {state.uv_exe, "pip", "install", "--python", state.python_exe,
                                     "--compile-bytecode"};
    if (!state.bundled_wheel.empty()) {
        std::string extras;
        for (size_t i = 0; i < unique_ids.size(); ++i) {
            if (i > 0) extras.push_back(',');
            extras += unique_ids[i];
        }
        argv.push_back("--reinstall-package");
        argv.push_back("caliper");
        argv.push_back(state.bundled_wheel + "[" + extras + "]");
        return argv;
    }

    std::set<std::string> seen_reqs;
    for (const std::string& id : unique_ids) {
        const SetupFeatureSpec* f = find_feature_by_id(id);
        if (!f) continue;
        for (const std::string& req : f->pip_requirements) {
            if (seen_reqs.insert(req).second) {
                argv.push_back(req);
            }
        }
    }
    return argv;
}

int install_setup_features(const SetupEnvironmentState& state,
                           const std::vector<std::string>& feature_ids,
                           std::ostream& out,
                           std::ostream& err) {
    if (!require_tools("caliper setup", err)) return 1;
    if (!state.has_python || state.python_exe.empty()) {
        err << "caliper: private Python environment not found; run the install script first\n";
        return 1;
    }
    if (state.uv_exe.empty()) {
        err << "caliper: uv was not found in the runtime folder or on PATH\n";
        return 1;
    }
    if (feature_ids.empty()) {
        err << "caliper: no features requested\n";
        return 1;
    }
    for (const std::string& id : feature_ids) {
        if (!find_feature_by_id(id)) {
            err << "caliper: unknown feature: " << id
                << " (expected torch, examples, interp or notebook)\n";
            return 1;
        }
    }
    const std::vector<std::string> argv = build_feature_install_argv(state, feature_ids);
    if (argv.empty()) {
        err << "caliper: no features requested\n";
        return 1;
    }
    return tool_runner()->run_uv(argv, state.runtime_dir, "uv pip install", out, err);
}

std::vector<std::string> build_feature_remove_argv(const SetupEnvironmentState& state,
                                                   const std::vector<std::string>& remove_ids) {
    std::vector<std::string> unique_ids;
    std::set<std::string> remove_set;
    for (const std::string& id : remove_ids) {
        if (find_feature_by_id(id) && remove_set.insert(id).second) {
            unique_ids.push_back(id);
        }
    }
    if (unique_ids.empty()) return {};

    const bool removing_torch = remove_set.count("torch") > 0;

    std::vector<std::string> candidates;
    std::set<std::string> seen_candidates;
    auto add_candidate = [&](const std::string& pkg) {
        if (seen_candidates.insert(pkg).second) {
            candidates.push_back(pkg);
        }
    };
    for (const std::string& id : unique_ids) {
        const SetupFeatureSpec* f = find_feature_by_id(id);
        if (!f) continue;
        for (const std::string& pkg : f->uninstall_packages) {
            add_candidate(pkg);
        }
    }
    if (removing_torch) {
        // Removing torch also removes all packages of torch-dependent features (examples and interp).
        for (const char* dep_id : {"examples", "interp"}) {
            if (const SetupFeatureSpec* df = find_feature_by_id(dep_id)) {
                for (const std::string& pkg : df->uninstall_packages) {
                    add_candidate(pkg);
                }
            }
        }
    }

    std::set<std::string> keep;
    for (const SetupFeatureStatus& st : state.features) {
        if (!st.installed) continue;
        if (remove_set.count(st.id) > 0) continue;
        if (removing_torch && (st.id == "examples" || st.id == "interp")) {
            continue;
        }
        const SetupFeatureSpec* f = find_feature_by_id(st.id);
        if (!f) continue;
        for (const std::string& pkg : f->uninstall_packages) {
            keep.insert(pkg);
        }
    }

    std::vector<std::string> to_remove;
    for (const std::string& pkg : candidates) {
        if (keep.count(pkg) == 0) {
            to_remove.push_back(pkg);
        }
    }
    if (to_remove.empty()) return {};

    std::vector<std::string> argv = {state.uv_exe, "pip", "uninstall", "--python", state.python_exe};
    for (const std::string& pkg : to_remove) {
        argv.push_back(pkg);
    }
    return argv;
}

int remove_setup_features(const SetupEnvironmentState& state,
                          const std::vector<std::string>& feature_ids,
                          std::ostream& out,
                          std::ostream& err) {
    if (!require_tools("caliper setup", err)) return 1;
    if (!state.has_python || state.python_exe.empty()) {
        err << "caliper: private Python environment not found; run the install script first\n";
        return 1;
    }
    if (state.uv_exe.empty()) {
        err << "caliper: uv was not found in the runtime folder or on PATH\n";
        return 1;
    }
    if (feature_ids.empty()) {
        err << "caliper: no features requested\n";
        return 1;
    }
    for (const std::string& id : feature_ids) {
        if (!find_feature_by_id(id)) {
            err << "caliper: unknown feature: " << id
                << " (expected torch, examples, interp or notebook)\n";
            return 1;
        }
    }
    const std::vector<std::string> argv = build_feature_remove_argv(state, feature_ids);
    if (argv.empty()) {
        out << "caliper: no packages to remove; requested packages are still needed by other installed features\n";
        return 0;
    }
    return tool_runner()->run_uv(argv, state.runtime_dir, "uv pip uninstall", out, err);
}

int run_setup(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err) {
    if (cl.setup_remove) {
        const SetupEnvironmentState state = probe_setup_features(ctx.setup_runtime_dir);
        return remove_setup_features(state, cl.operands, out, err);
    }
    if (cl.setup_python) {
        const SetupEnvironmentState state = resolve_setup_state(ctx.setup_runtime_dir);
        if (state.has_python) {
            out << state.python_exe << "\n";
            return 0;
        }
        err << "caliper: private Python environment not found; run the install script first\n";
        return 1;
    }

    if (cl.operands.empty() || cl.setup_list) {
        const SetupEnvironmentState state = probe_setup_features(ctx.setup_runtime_dir);
        if (cl.setup_json) {
            using caliper_net::Json;
            Json j = Json::object();
            j.set("runtime_dir", state.runtime_dir);
            j.set("python", state.python_exe);
            j.set("uv", state.uv_exe);
            j.set("caliper", state.has_caliper);
            j.set("agent", state.has_agent);
            Json feats = Json::array();
            for (const SetupFeatureStatus& f : state.features) {
                Json item = Json::object();
                item.set("id", f.id);
                item.set("title", f.title);
                item.set("installed", f.installed);
                item.set("summary", f.summary);
                feats.push(std::move(item));
            }
            j.set("features", std::move(feats));
            out << j.dump() << "\n";
            return 0;
        }

        out << "runtime   " << (state.runtime_dir.empty() ? "not found" : state.runtime_dir) << "\n";
        out << "python    " << (state.has_python ? state.python_exe : "not installed") << "\n";
        out << "caliper   " << (state.has_caliper ? "installed" : "not installed") << "\n";
        out << "agent     " << (state.has_agent ? "installed" : "not installed") << "\n";
        out << "uv        " << (state.uv_exe.empty() ? "not found" : state.uv_exe) << "\n";
        out << "\nfeatures:\n";
        size_t id_w = 0;
        for (const SetupFeatureStatus& f : state.features) {
            id_w = std::max(id_w, f.id.size());
        }
        const size_t status_w = std::strlen("not installed");
        for (const SetupFeatureStatus& f : state.features) {
            out << "  " << pad_right(f.id, id_w) << "  "
                << pad_right(f.installed ? "installed" : "not installed", status_w) << "  "
                << f.summary << "\n";
        }
        return 0;
    }

    const SetupEnvironmentState state = resolve_setup_state(ctx.setup_runtime_dir);
    return install_setup_features(state, cl.operands, out, err);
}

}  // namespace caliper_host
