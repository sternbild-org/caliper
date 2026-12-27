// The report of the long-test notice (tests/support/test_thread_stacks.h) in a test that waits for a child.
#include <doctest/doctest.h>

#include "support/platform/test_proc_posix.h"
#include "support/test_thread_stacks.h"

#include <cstdio>
#include <memory>
#include <string>
#include <thread>

#include <unistd.h>

TEST_CASE("The stack report of a test includes the stacks of its child") {
    Proc child;
    REQUIRE(child.start(CALIPER_ACP_TEST_CHILD, {"close-stdin"}, {}));
    REQUIRE(child.read_until("closed"));  // The child now waits for a signal.

    std::unique_ptr<FILE, decltype(&std::fclose)> output(std::tmpfile(), &std::fclose);
    REQUIRE(output);
    std::fflush(stderr);
    const int saved = dup(STDERR_FILENO);
    REQUIRE(saved >= 0);
    REQUIRE(dup2(fileno(output.get()), STDERR_FILENO) == STDERR_FILENO);
    std::thread([] { caliper_test::report_thread_stacks("child"); }).join();
    std::fflush(stderr);
    dup2(saved, STDERR_FILENO);
    close(saved);

    std::rewind(output.get());
    std::string report;
    char buffer[4096];
    while (const auto count = std::fread(buffer, 1, sizeof buffer, output.get())) report.append(buffer, count);
    INFO(report);
    CHECK(report.find("(pid " + std::to_string(getpid()) + ")") != std::string::npos);
    CHECK(report.find("(pid " + std::to_string(child.pid) + ")") != std::string::npos);
    CHECK(report.find("wait_for_signal") != std::string::npos);
}
