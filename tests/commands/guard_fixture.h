#pragma once
#include <doctest/doctest.h>
#include "app/builder/app_session.h"
#include "protocol/caliper_codes.gen.h"
#include "core/platform/crash_guard.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "app/api/process_start.h"
#include "core/jobs/job_system.h"
#include "protocol/net/json.h"
#include "../support/test_temp.h"
#include <caliper/fixture_host.h>
#include <caliper/services/jobs_v1.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <stdexcept>
#include <string>
#include <thread>
#include "../support/test_wait.h"
using namespace caliper_host;

static bool names_a_fault(const std::string& fault) {
    // POSIX guard reports "SIGSEGV (...)" / "SIGBUS (...)", Windows "SEH ...".
    return fault.find("SIG") != std::string::npos ||
           fault.find("SEH") != std::string::npos;
}

#if defined(__SANITIZE_THREAD__)
constexpr bool kThreadSanitizer = true;
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
constexpr bool kThreadSanitizer = true;
#else
constexpr bool kThreadSanitizer = false;
#endif
#else
constexpr bool kThreadSanitizer = false;
#endif

inline bool skip_deliberate_fault() {
    // TSan's stack and shadow memory change how deliberate memory faults arrive.
    // In particular, the recursion can spin instead of reaching its guard page.
    if constexpr (kThreadSanitizer) {
        MESSAGE("deliberate memory fault skipped under ThreadSanitizer");
        return true;
    }
    return false;
}

// Hang guard: stops a stuck test, not a speed bar.
inline bool wait_for(const std::function<bool()>& pred, int ms) {
    const auto until = std::chrono::steady_clock::now() +
                       std::chrono::milliseconds(caliper_test::scaled_wait(ms));
    while (std::chrono::steady_clock::now() < until) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return pred();
}
