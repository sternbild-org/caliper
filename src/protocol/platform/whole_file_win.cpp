// Keep the native path so a file name need not fit the current code page.
#include "protocol/platform/whole_file.h"

namespace caliper {

std::FILE* WholeFile::open_exclusive(const std::filesystem::path& path) {
    return _wfopen(path.c_str(), L"wbx");
}

}  // namespace caliper
