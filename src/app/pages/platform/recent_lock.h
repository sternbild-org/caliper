// Serializes updates to the recent project list with a directory lock.
#pragma once

#include <filesystem>
#include <memory>
#include <string>

namespace caliper_host {
// The same lock must cover the read and atomic replacement. Destruction
// releases the lock even when the reader or writer returns an error.
struct ProjectLock {
    virtual ~ProjectLock() = default;
};
std::unique_ptr<ProjectLock> lock_projects(const std::filesystem::path& dir, std::string* why, bool* busy);
}
