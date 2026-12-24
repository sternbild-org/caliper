// Native and browser hosts without the Mac uptime clock use the monotonic
// C++ clock. This call has no shared writable state and cannot fail.
#include "protocol/base/load_log.h"
#include <chrono>

std::int64_t caliper_load::now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
