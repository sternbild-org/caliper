#pragma once

#include <filesystem>
#include <fstream>

namespace permission_fixture {
namespace fs = std::filesystem;
inline std::string dir(const std::string& name) {
    const fs::path d = fs::path(CALIPER_BUILDER_TEST_TMP) / "permissions" / name;
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d);
    return d.string();
}

inline void write(const std::string& path, const std::string& text) {
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

// New fixtures must be writable by their owner alone when POSIX checks apply.
void make_private(const std::string& path);
void check_saved_file(const std::string& path);

}  // namespace permission_fixture
