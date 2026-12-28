// The end of the stand-in host when a thread other than its main thread takes the stop signal. The kernel gives a
// signal for a process to any thread that does not block it. Only Linux can send a signal to one thread of another
// process.
#include <core/platform/subprocess.h>

#include <doctest/doctest.h>

#include <csignal>
#include <filesystem>
#include <memory>
#include <string>

using namespace caliper_builder::acp;
namespace fs = std::filesystem;

TEST_CASE("the stand-in host ends cleanly when its other threads take the stop signal") {
    fs::path root = fs::path(CALIPER_BUILDER_TEST_TMP) / "stop-on-other-threads";
    fs::remove_all(root);
    fs::create_directories(root);
    root = fs::canonical(root);
    const fs::path api_file = root / "api" / "api.json";
    SpawnOptions options;
    options.argv = {CALIPER_BUILDER_HOST_EXE, "--workspace", root / "workspace", "--api-dir", root / "api"};
    caliper_builder::Error error;
    const std::unique_ptr<Process> host = Process::spawn(options, &error);
    REQUIRE_MESSAGE(host, error.message);

    // The host names this file on stderr after its server thread starts. That thread runs until the end of the host.
    std::string report;
    while (report.find(api_file.string()) == std::string::npos) {
        char byte;
        std::size_t got;
        REQUIRE(host->read_stderr(&byte, 1, &got, -1) == IoStatus::ok);
        report += byte;
    }
    REQUIRE(fs::exists(api_file));

    const pid_t process = static_cast<pid_t>(host->pid());
    int sent = 0;
    for (const auto& task : fs::directory_iterator("/proc/" + std::to_string(process) + "/task")) {
        const pid_t thread = std::stoi(task.path().filename().string());
        if (thread != process && ::tgkill(process, thread, SIGTERM) == 0) ++sent;
    }
    REQUIRE(sent > 0);

    ExitStatus status;
    REQUIRE(host->wait_for(-1, &status));
    CHECK(status.exited);
    // ThreadSanitizer changes the exit code of a process with a report.
    CHECK(status.code == 0);
    CHECK_FALSE(fs::exists(api_file));
}
