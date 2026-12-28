// The end of the stand-in host when a thread other than its main thread takes the stop signal. The kernel gives a
// signal for a process to any thread that does not block it. Only Linux can send a signal to one thread of another
// process.
#include "core/session/tests/helpers.h"
#include "core/session/tests/platform/http_fixture_posix.h"

#include <csignal>

using namespace caliper_builder;
using namespace session_test;

TEST_CASE("the stand-in host ends cleanly when its other threads take the stop signal") {
    const std::string root = fresh_dir("stop-on-other-threads");
    const std::string api_file = root + "/api/api.json";
    acp::SpawnOptions options;
    options.argv = {CALIPER_BUILDER_HOST_EXE, "--workspace", root + "/workspace", "--api-dir", root + "/api"};
    Error error;
    const std::unique_ptr<acp::Process> host = acp::Process::spawn(options, &error);
    REQUIRE_MESSAGE(host, error.message);
    // The server thread runs before the host reports this file, and it runs until the end of the host.
    wait_for_api_file(*host, api_file);

    const pid_t process = static_cast<pid_t>(host->pid());
    int sent = 0;
    for (const auto& task : fs::directory_iterator("/proc/" + std::to_string(process) + "/task")) {
        const pid_t thread = std::stoi(task.path().filename().string());
        if (thread != process && ::tgkill(process, thread, SIGTERM) == 0) ++sent;
    }
    REQUIRE(sent > 0);

    acp::ExitStatus status;
    REQUIRE(host->wait_for(-1, &status));
    CHECK(status.exited);
    // ThreadSanitizer changes the exit code of a process with a report.
    CHECK(status.code == 0);
    CHECK_FALSE(fs::exists(api_file));
}
