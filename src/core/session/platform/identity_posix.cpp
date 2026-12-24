// Return the interpreter identity for review. The call owns its handle and returns
// an empty string when the interpreter cannot be inspected.
#include "core/session/runner_commands.h"
#include <filesystem>
#include "core/platform/file_time.h"
#include <sys/stat.h>

namespace caliper_builder {
namespace fs = std::filesystem;

std::string run_interpreter_identity(const std::string& path) {
    if (path.empty()) return {};
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0) return {};
    const auto modified = caliper::platform::modified_time(st);
    const auto changed = caliper::platform::changed_time(st);
    return std::to_string(st.st_dev) + ":" + std::to_string(st.st_ino) + ":" + std::to_string(st.st_mode) + ":" +
           std::to_string(st.st_size) + ":" + std::to_string(modified.tv_sec) + ":" + std::to_string(modified.tv_nsec) +
           ":" + std::to_string(changed.tv_sec) + ":" + std::to_string(changed.tv_nsec);
}

}  // namespace caliper_builder
