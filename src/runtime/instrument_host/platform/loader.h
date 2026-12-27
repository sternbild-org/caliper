#pragma once

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <toml++/toml.hpp>

namespace caliper_host {
void* lib_open(const char* path);
void* lib_sym(void* handle, const char* name);
std::string lib_error();

// Excludes the other threads of this process, also on a file system without locks.
std::mutex& stamp_mutex();

// The lock on the stamp of a data folder, held until destruction: stamp_mutex(),
// then <data_dir>/.caliper-data.lock. On macOS and Linux a shared reader only
// opens the lock file and locks nothing, because a rename publishes the whole
// stamp. On Windows it takes both, because an open stamp can stop its replacement.
// The OS drops the file lock when the process ends, so a crash never leaves
// the folder locked. The lock file stays in the folder: removing it while
// another process waits on it would let a third one take a second lock.
class StampLock {
public:
    enum class Mode { Shared, Exclusive };

    StampLock(const std::filesystem::path& dir, Mode mode);
    ~StampLock();
    // False when the lock file cannot be used.
    bool locked() const;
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
