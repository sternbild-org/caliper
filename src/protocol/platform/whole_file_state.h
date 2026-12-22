// Private native state. A failed close or sync prevents publication.
// Each platform releases its own handle and name in the destructor.
#pragma once
#include "protocol/platform/whole_file.h"

namespace caliper {

struct WholeFile::State {
    std::FILE* out = nullptr;
    std::filesystem::path target, temp;
    FileDurability durability;
    std::error_code error;
    // Only POSIX uses a directory descriptor for relative operations.
    int folder = -1;
    ~State();
    std::error_code sync();
};

}  // namespace caliper
