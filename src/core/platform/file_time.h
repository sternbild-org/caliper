#pragma once

#include <ctime>

struct stat;

namespace caliper::platform {

// Convert a clock reading without the shared buffer of gmtime or localtime.
// A failed conversion leaves the zero-initialized fields unchanged.
std::tm utc_time(std::time_t value);
std::tm local_time(std::time_t value);

// POSIX permission stamps and interpreter reviews need nanosecond precision.
timespec modified_time(const struct stat& info);
timespec changed_time(const struct stat& info);

}
