// A demo checkout verifies the repository revision for an installation or update.
#include "cli/demo_checkout.h"

#include "cli/demo_install.h"
#include "cli/platform/tools.h"
#include "protocol/platform/process.h"

#include <algorithm>
#include <cstdlib>
#include <set>

namespace caliper_host {

namespace fs = std::filesystem;

namespace {

const std::set<std::string>& git_unset_env() {
    static const std::set<std::string> kUnset = {"GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE"};
    return kUnset;
}

}  // namespace

std::string find_git_executable() {
    const char sep = caliper::platform::path_list_separator();
    const auto name = program_name("git");
    if (const char* path_env = std::getenv("PATH"); path_env && *path_env) {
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
    }
    return fallback_git();
}

std::string DemoCheckout::head() const {
    if (git_exe.empty()) return {};
    std::error_code ec;
    if (!fs::is_directory(repo_dir, ec)) return {};
    std::string raw;
    if (!tool_runner()->capture({git_exe, "-C", repo_dir.string(), "rev-parse", "HEAD"}, git_unset_env(), &raw)) {
        return {};
    }
    return trim_output(raw);
}


bool DemoCheckout::prepare(Mode mode, const DemoSpec& demo, const DemoInstallOptions& opts,
                           std::ostream& out, std::ostream& err) {
    const bool update = mode == Mode::Update;
    std::error_code ec;
    std::string captured;
    if (!update || !fs::is_directory(repo_dir, ec)) {
        emit_progress(opts, "Cloning " + demo.title + " repository...");
        const int clone_rc = tool_runner()->run_demo_tool(
            {git_exe, "clone", "--no-checkout", demo.repository, repo_dir.string()},
            "",
            {},
            git_unset_env(),
            opts,
            out,
            err,
            &captured);
        if (clone_rc != 0) {
            if (demo_cancelled(opts)) return false;
            if (opts.json_output && !captured.empty()) err << captured;
            err << kDemoErrorPrefix << "git clone failed for demo '" << demo.id << "'\n";
            return false;
        }
    } else {
        emit_progress(opts, "Fetching " + demo.title + " updates...");
        captured.clear();
        const int fetch_rc = tool_runner()->run_demo_tool(
            {git_exe, "-C", repo_dir.string(), "fetch", demo.repository},
            "",
            {},
            git_unset_env(),
            opts,
            out,
            err,
            &captured);
        if (fetch_rc != 0) {
            if (demo_cancelled(opts)) return false;
            // Try fetching the specific commit directly before giving up.
            captured.clear();
            const int fetch_commit_rc = tool_runner()->run_demo_tool(
                {git_exe, "-C", repo_dir.string(), "fetch", demo.repository, demo.commit},
                "",
                {},
                git_unset_env(),
                opts,
                out,
                err,
                &captured);
            if (fetch_commit_rc != 0) {
                if (demo_cancelled(opts)) return false;
                if (opts.json_output && !captured.empty()) err << captured;
                err << kDemoErrorPrefix << "git fetch failed for demo '" << demo.id << "'\n";
                return false;
            }
        }
    }

    emit_progress(opts, "Checking out pinned commit...");
    captured.clear();
    int co_rc = tool_runner()->run_demo_tool(
        {git_exe, "-C", repo_dir.string(), "checkout", "--detach", demo.commit},
        "",
        {},
        git_unset_env(),
        opts,
        out,
        err,
        &captured);
    if (co_rc != 0) {
        if (demo_cancelled(opts)) return false;
        captured.clear();
        const int fetch_commit_rc = tool_runner()->run_demo_tool(
            {git_exe, "-C", repo_dir.string(), "fetch", update ? demo.repository : "origin", demo.commit},
            "",
            {},
            git_unset_env(),
            opts,
            out,
            err,
            &captured);
        if (fetch_commit_rc == 0) {
            captured.clear();
            co_rc = tool_runner()->run_demo_tool(
                {git_exe, "-C", repo_dir.string(), "checkout", "--detach", demo.commit},
                "",
                {},
                git_unset_env(),
                opts,
                out,
                err,
                &captured);
        }
    }
    if (co_rc != 0) {
        if (demo_cancelled(opts)) return false;
        if (opts.json_output && !captured.empty()) err << captured;
        if (update)
            err << kDemoErrorPrefix << "failed to check out pinned commit " << demo.commit << " for demo '"
                << demo.id << "'\n";
        else
            err << kDemoErrorPrefix << "commit pin mismatch for demo '" << demo.id << "': could not check out "
                << demo.commit << "\n";
        return false;
    }

    if (demo_cancelled(opts)) {
        err << kDemoErrorPrefix << "cancelled\n";
        return false;
    }
    actual_commit = head();
    if (actual_commit != demo.commit) {
        err << kDemoErrorPrefix << "commit pin mismatch for demo '" << demo.id << "': expected " << demo.commit
            << ", got " << (actual_commit.empty() ? "<unknown>" : actual_commit) << "\n";
        return false;
    }

    if (!update) return true;
    // A checkout at the same pin leaves deleted worktree files absent.
    // Restore only those files, without overwriting edits to existing files.
    std::string deleted;
    if (!tool_runner()->capture({git_exe, "-C", repo_dir.string(), "ls-files", "--deleted", "-z"}, git_unset_env(), &deleted)) {
        err << kDemoErrorPrefix << "cannot inspect missing demo files\n";
        return false;
    }
    std::vector<std::string> missing;
    for (std::size_t begin = 0, end; (end = deleted.find('\0', begin)) != std::string::npos; begin = end + 1)
        missing.push_back(deleted.substr(begin, end - begin));
    for (std::size_t begin = 0; begin < missing.size(); begin += 128) {
        std::vector<std::string> args = {git_exe, "--literal-pathspecs", "-C", repo_dir.string(),
                                         "restore", "--source", demo.commit, "--worktree", "--"};
        args.insert(args.end(), missing.begin() + begin, missing.begin() + std::min(begin + 128, missing.size()));
        if (tool_runner()->run_demo_tool(args, "", {}, git_unset_env(), opts, out, err, nullptr) != 0) {
            err << kDemoErrorPrefix << "cannot restore missing demo files\n";
            return false;
        }
    }
    return true;
}

}  // namespace caliper_host
