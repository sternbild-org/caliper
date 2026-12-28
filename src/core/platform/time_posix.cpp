// The time functions convert a clock value to UTC or local time in a separate buffer for each call.
#include "core/platform/file_time.h"

namespace caliper::platform {

std::tm utc_time(std::time_t value) {
    std::tm result{};
    gmtime_r(&value, &result);
    return result;
}

std::tm local_time(std::time_t value) {
    std::tm result{};
    localtime_r(&value, &result);
    return result;
}

}
