// Resolve app paths and enforce the data guard. Set overrides before threads
// start. A guarded run without its own data folder must stop before writes.
#include "protocol/base/app_paths.h"
#include "protocol/base/process_info.h"
#include "protocol/base/system_paths.h"
#include "protocol/env_gen.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <system_error>

namespace fs = std::filesystem;

namespace caliper {

namespace {

// The guard's marker (app_data_guard()); a string literal, set before threads.
std::atomic<const char*> g_guard_what{nullptr};

// Why the environment makes this a test or hidden run, "" when it does not:
// CALIPER_HIDDEN=1, or the first CALIPER_TEST_* variable that is not empty.
std::string guard_reason_from_environment() {
    if (const char* h = std::getenv(caliper_env::kHidden); h && std::strcmp(h, "1") == 0)
        return std::string("the hidden app (") + caliper_env::kHidden + "=1)";
    static const char kPrefix[] = "CALIPER_TEST_";
    for (char** e = platform::environment(); e && *e; ++e) {
        const char* kv = *e;
        if (std::strncmp(kv, kPrefix, sizeof(kPrefix) - 1) != 0) continue;
        const char* eq = std::strchr(kv, '=');
        if (!eq || eq[1] == '\0') continue;
        return "a test run (" + std::string(kv, eq) + " is set)";
    }
    return {};
}

// The default folder and whether it was given explicitly (CALIPER_DATA_DIR),
// read once, at the first lookup. Creates nothing.
struct DefaultDir {
    std::string path;
    bool given = false;
};

const DefaultDir& resolved_default() {
    static const DefaultDir dir = [] {
        if (const char* env = std::getenv(caliper_env::kDataDir); env && *env)
            return DefaultDir{fs::path(env).string(), true};
        return DefaultDir{platform::app_data_dir().string(), false};
    }();
    return dir;
}

// CALIPER_DATA_DIR when it is set and not empty, else the OS default, which a
// test or hidden run refuses (THE GUARD, app_paths.h): it says why on standard
// error and ends the process with exit code 1, before anything is created.
// Whether `path` is `root` or lies under it, by their lexically normal
// absolute forms and, where they exist, with links resolved.
bool is_or_under(const fs::path& path, const fs::path& root) {
    std::error_code ec;
    fs::path p = fs::weakly_canonical(fs::absolute(path, ec), ec);
    if (ec) p = fs::absolute(path, ec).lexically_normal();
    ec.clear();
    fs::path r = fs::weakly_canonical(fs::absolute(root, ec), ec);
    if (ec) r = fs::absolute(root, ec).lexically_normal();
    auto pi = p.begin();
    for (auto ri = r.begin(); ri != r.end(); ++ri, ++pi) {
        if (ri->empty()) continue;   // a trailing separator
        if (pi == p.end() || *pi != *ri) return false;
    }
    return !r.empty();
}

const std::string& default_app_data_dir() {
    const DefaultDir& dir = resolved_default();
    // In a test or hidden run the folder must be one of the run's own: not
    // the OS default because none was given, and not a folder given inside it.
    if (!dir.given || is_or_under(dir.path, platform::app_data_dir())) {
        const std::string why = app_data_guard_reason();
        if (!why.empty()) {
            std::fprintf(stderr,
                         dir.given ? "caliper: %s was given a data folder inside your app-data folder, %s; set "
                                     "%s to a folder of its own\n"
                                   : "caliper: %s has no data folder of its own and would use your "
                                     "app-data folder %s; set %s to a folder of its own\n",
                         why.c_str(), dir.path.c_str(), caliper_env::kDataDir);
            std::fflush(stdout);
            std::fflush(stderr);
            // No static destructors: other threads may be running.
            std::_Exit(1);
        }
    }
    return dir.path;
}

} // anonymous namespace

void app_data_guard(const char* what) {
    g_guard_what.store(what && *what ? what : "a test or hidden run");
}

std::string app_data_guard_reason() {
    if (const char* what = g_guard_what.load()) return what;
    static const std::string from_env = guard_reason_from_environment();
    return from_env;
}

// Embed v1.1 override root. Empty => no override (the OS default is used). The
// caliper exe never sets this, so its default path resolution is unchanged.
namespace {
std::string g_override_root;   // "" = unset
}

void set_app_data_dir_override(const std::string& dir) {
    if (dir.empty()) { g_override_root.clear(); return; }
    std::error_code ec;
    fs::create_directories(dir, ec);   // best-effort, mirrors compute_app_data_dir
    g_override_root = fs::path(dir).string();
}

const std::string& app_data_dir() {
    if (!g_override_root.empty()) return g_override_root;
    // Created once, at the first call. Even if that fails the path is
    // returned; callers fail gracefully when their own file operations do.
    static const bool created = [] {
        std::error_code ec;
        fs::create_directories(default_app_data_dir(), ec);
        return true;
    }();
    (void)created;
    return default_app_data_dir();
}

std::string app_data_location() {
    return g_override_root.empty() ? default_app_data_dir() : g_override_root;
}

std::string app_data_path(const std::string& filename) {
    return (fs::path(app_data_dir()) / filename).string();
}

std::string shipped_instruments_dir() {
    const std::string dir = executable_dir();
    if (dir.empty()) return {};
    const auto plugins = platform::plugins(dir);
    if (!plugins.empty()) return plugins.string();
    return (fs::path(dir) / "instruments").string();
}

std::string user_instruments_dir() {
    if (const char* dir = std::getenv(caliper_env::kUserInstrumentsDir); dir && *dir)
        return dir;
    return (fs::path(app_data_location()) / "instruments").string();
}

std::string default_workspace_dir() {
    return (fs::path(app_data_location()) / "workspace").string();
}

namespace {

bool has_demo_manifest(const fs::path& examples_dir) {
    std::error_code ec;
    if (!fs::is_directory(examples_dir, ec) || ec) return false;
    fs::directory_iterator it(examples_dir, ec);
    for (const fs::directory_iterator end; !ec && it != end; it.increment(ec)) {
        std::error_code sec;
        const fs::file_status st = fs::symlink_status(it->path(), sec);
        if (sec || fs::is_symlink(st) || !fs::is_directory(st)) continue;
        const fs::path manifest = it->path() / "demo.toml";
        std::error_code mec;
        const fs::file_status mst = fs::symlink_status(manifest, mec);
        if (!mec && !fs::is_symlink(mst) && fs::is_regular_file(mst)) return true;
    }
    return false;
}

} // anonymous namespace

std::string shipped_examples_dir() {
    const std::string res = bundle_resources_dir();
    if (!res.empty()) {
        const fs::path bundled = (fs::path(res) / "examples").lexically_normal();
        std::error_code ec;
        if (fs::is_directory(bundled, ec) && !ec) return bundled.string();
        return {};
    }

    return find_examples_dir(executable_dir());
}

std::string find_examples_dir(const std::string& start_dir) {
    if (start_dir.empty()) return {};
    fs::path base(start_dir);
    // A build can put the executable in build/tests/Release below the source root.
    for (int depth = 0; depth <= 3; ++depth) {
        const fs::path candidate = (base / "examples").lexically_normal();
        if (has_demo_manifest(candidate)) {
            std::error_code can_ec;
            const fs::path canon = fs::canonical(candidate, can_ec);
            return (can_ec ? candidate : canon).string();
        }
        if (!base.has_parent_path()) break;
        const fs::path parent = base.parent_path();
        if (parent == base) break;
        base = parent;
    }
    return {};
}

std::string demo_workspaces_root() {
    return (fs::path(app_data_location()) / "demos").string();
}

std::string managed_runtime_dir() {
    const auto installed = platform::installed_runtime();
    if (!installed.empty()) return installed.string();
    // Calling app_data_location() in a guarded run without an explicit safe
    // CALIPER_DATA_DIR (or embed override) terminates the process.
    const auto can_query_app_data = []() -> bool {
        if (!g_override_root.empty()) return true;
        if (app_data_guard_reason().empty()) return true;
        const char* env = std::getenv(caliper_env::kDataDir);
        return env && *env && !is_or_under(fs::path(env), platform::app_data_dir());
    };

    const bool app_data_safe = can_query_app_data();
    std::string data_dir;
    if (app_data_safe) {
        data_dir = app_data_location();
        std::error_code ec;
        if (fs::is_directory(fs::path(data_dir) / "venv", ec)) return data_dir;
    }

    const std::string exe = executable_dir();
    if (!exe.empty()) {
        const fs::path exe_path(exe);
        std::error_code ec;
        const auto bundled = platform::bundle_runtime(exe_path);
        if (!bundled.empty()) return bundled.string();
        const fs::path rel_share =
            (exe_path.parent_path() / "share" / "caliper").lexically_normal();
        if (fs::is_directory(rel_share / "venv", ec)) return rel_share.string();
    }

    return app_data_safe ? data_dir : std::string();
}

std::string managed_python_executable() {
    const std::string dir = managed_runtime_dir();
    if (dir.empty()) return {};
    const fs::path py = fs::path(dir) / "venv" / platform::venv_python();
    std::error_code ec;
    if (fs::is_regular_file(py, ec)) return py.string();
    return {};
}

} // namespace caliper
