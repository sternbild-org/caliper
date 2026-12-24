#pragma once
#include <sys/stat.h>
#include <utility>

namespace caliper_host::settings {
inline auto times(const struct stat& info) {
    return std::pair{info.st_mtimespec, info.st_ctimespec};
}
}
