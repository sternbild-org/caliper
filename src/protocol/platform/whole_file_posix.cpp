// Exclusive creation applies the caller's file mode mask to the new sibling.
#include "protocol/platform/whole_file.h"

namespace caliper {

std::FILE* WholeFile::open_exclusive(const std::filesystem::path& path) {
    return std::fopen(path.c_str(), "wbx");
}

}  // namespace caliper
