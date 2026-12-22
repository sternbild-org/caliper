#pragma once
// The start of the hidden app, for each suite that runs it as a process: the app to start, and
// the check of the renderer that it reports. Only a machine without a device skips a case, as
// gpu_skip.h describes, thus a binary with these cases ends with CALIPER_GPU_TEST_MAIN() and its
// entry registers SKIP_RETURN_CODE 77.
#include "gpu_skip.h"

#include <cstdlib>
#include <string>

namespace caliper_test {

// Direct runs can omit the app. A required GPU run must exercise it.
// The device control in Testing, GPU Tests, applies before any child starts.
inline const char* app_executable() {
    const char* exe = std::getenv(caliper_env::kTestCaliperExe);
    if (!exe || !*exe) {
        REQUIRE_MESSAGE(!require_gpu(), "missing " << std::string(caliper_env::kTestCaliperExe));
        MESSAGE("the app case is not run: it needs " << std::string(caliper_env::kTestCaliperExe));
        return nullptr;
    }
    if (force_no_gpu()) {
        CALIPER_NOTE_NO_GPU("no device by request of " << std::string(caliper_env::kTestForceNoGpu));
        return nullptr;
    }
    return exe;
}

// True when the app started its renderer. False, with the skip counted, when it found no device.
// Each other start fails the case. `code` is the exit code of the app, or 0 while it runs.
inline bool app_renderer_ready(const std::string& log, int code) {
    // The app links the one renderer of its platform (src/runtime/renderer/renderer_factory.cpp).
    for (const char* renderer : {"metal", "vulkan"}) {
        const auto start = app_renderer_start(log, code, renderer);
        if (start == AppRendererStart::started) return true;
        if (start == AppRendererStart::no_device) {
            CALIPER_NOTE_NO_GPU("no device for " << std::string(renderer));
            return false;
        }
    }
    FAIL("the app did not start its renderer\n" << log);
    return false;
}

}  // namespace caliper_test
