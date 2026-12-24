#include "test_temp.h"
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <random>
#include <string>
#include "protocol/platform/process.h"

namespace caliper_test {

std::filesystem::path unique_temp_path(const std::string& name) {
    const long pid = caliper::platform::process_id();
    std::random_device rd;
    const uint64_t r = (uint64_t)rd() << 32 | (uint64_t)rd();
    // Reserve space for the decimal PID, two separators, 16 hex digits and the terminator.
    char suffix[48];
    std::snprintf(suffix, sizeof suffix, "-%ld-%016llx", pid, (unsigned long long)r);
    return std::filesystem::temp_directory_path() / (name + suffix);
}

}  // namespace caliper_test
