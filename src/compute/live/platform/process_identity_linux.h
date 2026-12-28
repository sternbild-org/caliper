#pragma once

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace caliper_live {
// Field 2 can contain spaces, closing parentheses and newlines. Fields 3
// through 22 begin after the last closing parenthesis.
inline uint64_t proc_stat_start_ticks(std::string_view stat) {
    const size_t end = stat.rfind(')');
    if (end == std::string_view::npos || stat.substr(end + 1, 1) != " ") return 0;
    stat.remove_prefix(end + 2);
    for (int field = 3; field < 22; ++field) {
        const size_t sep = stat.find(' ');
        if (sep == std::string_view::npos) return 0;
        stat.remove_prefix(sep + 1);
    }
    const auto start = stat.substr(0, stat.find(' '));
    uint64_t ticks = 0;
    const auto parsed = std::from_chars(start.data(), start.data() + start.size(), ticks);
    return parsed.ec == std::errc{} && parsed.ptr == start.data() + start.size() ? ticks : 0;
}

inline std::string read_proc_file(const std::string& path) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return {};
    std::string value;
    char buffer[4096];
    while (const size_t n = std::fread(buffer, 1, sizeof buffer, fp)) value.append(buffer, n);
    const bool ok = !std::ferror(fp);
    std::fclose(fp);
    return ok ? value : std::string{};
}

// The start time of a process counts from the boot, so a record also names the boot.
inline const std::string& boot_id() {
    static const std::string id = [] {
        std::string value = read_proc_file("/proc/sys/kernel/random/boot_id");
        if (!value.empty() && value.back() == '\n') value.pop_back();
        return value;
    }();
    return id;
}

}  // namespace caliper_live
