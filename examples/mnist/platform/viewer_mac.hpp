#pragma once
#include <spawn.h>
#include <stdlib.h>
#include <sys/wait.h>
extern char** environ;
#include <unistd.h>
#include <cerrno>
namespace mnist {
struct ViewerChildReaper {
    pid_t pid = -1;

    void poll() noexcept {
        if (pid <= 0) return;
        int status = 0;
        const pid_t r = ::waitpid(pid, &status, WNOHANG);
        if (r == pid || (r < 0 && errno == ECHILD)) {
            pid = -1;
        }
    }

    ~ViewerChildReaper() { poll(); }
};

pid_t maybe_launch_viewer(const std::string& session_name, const char* argv0) {
    if (session_name.empty()) return -1;
    std::vector<std::filesystem::path> candidates;
    if (std::string env_viewer = mnist::read_env("CALIPER_VIEWER"); !env_viewer.empty()) {
        candidates.emplace_back(env_viewer);
    }
    if (argv0 != nullptr && *argv0 != '\0') {
        std::error_code ec;
        const std::filesystem::path exe = std::filesystem::weakly_canonical(std::filesystem::path(argv0), ec);
        if (!ec) {
            const std::filesystem::path dir = exe.parent_path();
            candidates.push_back(dir / "caliper-viewer");
            candidates.push_back(dir.parent_path().parent_path() / "caliper-viewer");
        }
    }
    for (const std::filesystem::path& cand : candidates) {
        if (::access(cand.c_str(), X_OK) != 0) continue;
        std::string prog = cand.string();
        std::string flag = "--session";
        std::string sess = session_name;
        char* spawn_argv[] = {prog.data(), flag.data(), sess.data(), nullptr};
        pid_t child = 0;
        if (posix_spawn(&child, prog.c_str(), nullptr, nullptr, spawn_argv, environ) == 0) {
            return child;
        }
    }
    return -1;
}

struct LocalViewer {
    ViewerChildReaper child;
    LocalViewer(caliper::Session& session, bool hidden, const char* program) {
        std::cout << "session " << session.local_session() << " (pid " << caliper::detail::sender_pid()
                  << "): waiting for caliper-viewer to attach (file " << session.local_session_file()
                  << ")" << std::endl;
        if (!hidden) child.pid = maybe_launch_viewer(session.local_session(), program);
    }
    void poll() { child.poll(); }
    const char* timeout_notice() const { return "caliper-viewer did not attach within "; }
};
}  // namespace mnist
