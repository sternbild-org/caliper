// One writer for a file that takes its final name only when it is complete.
#pragma once

#include <filesystem>
#include <fstream>
#include <string_view>
#include <system_error>

namespace caliper {

// Writes all the bytes and closes the file. A stream holds a small text until the close, thus a full disk shows
// its error only there. After an error the incomplete file is gone and the result is false. The caller writes to a
// temporary name and renames the file only after a success.
inline bool write_complete_file(const std::filesystem::path& file, std::string_view bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (out) return true;
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
    return false;
}

}  // namespace caliper
