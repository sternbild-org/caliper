#include "test_thread_stacks.h"
#include "platform/stacks.h"
#include <cstdio>
#include <exception>
#include <string>

namespace caliper_test {
void report_thread_stacks(const std::string& name) noexcept {
    protect_report_pipe();
    std::fprintf(stderr, "\nTest %s is still active.\n", name.c_str());
    try {
        if (dump_thread_stacks()) return;
    } catch (const std::exception&) {
        // Diagnostic failures do not affect the case.
    }
    std::fputs("Thread diagnostics are unavailable.\n", stderr);
}

}  // namespace caliper_test
