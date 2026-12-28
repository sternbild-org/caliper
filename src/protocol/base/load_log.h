// Native load diagnostics. Local producers and the viewer share a monotonic clock.
#pragma once

#include "protocol/base/process_info.h"
#include "protocol/env_gen.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <string_view>
#include <thread>

namespace caliper_load {

inline std::FILE* open_log() {
    const char* path = std::getenv(caliper_env::kLoadLog);
    if (path && *path) {
        if (auto* f = std::fopen(path, "ab")) {
            std::setvbuf(f, nullptr, _IONBF, 0);
            return f;
        }
    }
    return nullptr;
}

// Only native processes can open a file in the host file system.
extern std::FILE* const file;
std::int64_t now();

inline void record(std::string_view stage, std::string_view item, std::int64_t start,
                   std::int64_t end, std::int64_t step = -1) {
    const auto pid = caliper::platform::process_id();
    static thread_local const auto thread = std::hash<std::thread::id>{}(std::this_thread::get_id());
    std::string row(stage);
    row += '\t';
    for (char c : item) row += c == '\t' || c == '\n' || c == '\r' ? ' ' : c;
    row += '\t' + std::to_string(start) + '\t' + std::to_string(end) + '\t' + std::to_string(step);
    row += '\t' + std::to_string(pid) + '\t' + std::to_string(thread) + '\n';
    std::fwrite(row.data(), 1, row.size(), file);
}

struct Span {
    std::string_view stage, item;
    std::int64_t start = file ? now() : 0;
    void finish() {
        if (start) {
            record(stage, item, start, now());
            start = 0;
        }
    }
    ~Span() { finish(); }
};

}  // namespace caliper_load
