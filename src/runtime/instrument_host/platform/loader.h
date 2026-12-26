#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <toml++/toml.hpp>

namespace caliper_host {
void* lib_open(const char* path);
void* lib_sym(void* handle, const char* name);
std::string lib_error();

// The lock on <data_dir>/.caliper-data.lock, held until destruction. Only
// Windows locks a shared reader, because an open stamp can stop its replacement
// there. The OS drops the lock when the process ends, so a crash never leaves
// the folder locked. The lock file stays in the folder: removing it while
// another process waits on it would let a third one take a second lock.
class StampLock {
public:
    enum class Mode { Shared, Exclusive };

    StampLock(const std::filesystem::path& dir, Mode mode);
    ~StampLock();
    StampLock(const StampLock&) = delete;
    StampLock& operator=(const StampLock&) = delete;

private:
    struct State;
    std::unique_ptr<State> state_;
};

toml::table read_stamp(const std::filesystem::path& stamp);
// Flush before replacement. A reader must see either the old stamp or the new one.
bool write_and_replace_stamp(const std::filesystem::path& tmp, const std::filesystem::path& stamp,
                             const std::string& body);
}  // namespace caliper_host
