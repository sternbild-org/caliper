// On macOS, this function returns the modification time and the status change
// time of the settings file. It copies the fields in that order from the
// caller's `stat` record on the caller's thread. It keeps no state,
// reads no file and reports no errors.
#pragma once
#include <sys/stat.h>
#include <utility>

namespace caliper_host::settings {
inline auto times(const struct stat& info) {
    return std::pair{info.st_mtimespec, info.st_ctimespec};
}
}
