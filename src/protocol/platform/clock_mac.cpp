// Both Python and the native sender measure elapsed nanoseconds on the
// uptime clock. The kernel supplies the value to each thread.
#include "protocol/base/load_log.h"
#include <time.h>

std::int64_t caliper_load::now() {
    return static_cast<std::int64_t>(clock_gettime_nsec_np(CLOCK_UPTIME_RAW));
}
