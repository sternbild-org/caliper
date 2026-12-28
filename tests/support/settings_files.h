// The files of the settings cases: an empty folder for each case and whole text files.
#pragma once

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>

namespace settings_test {
namespace fs = std::filesystem;

inline std::string tmp_dir(const std::string& name) {
    const fs::path d = fs::path(CALIPER_BLUEPRINT_TEST_TMP) / "agent-settings" / name;
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d);
    return d.string();
}

inline std::string read_text(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

inline void write_text(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
    out.close();
    REQUIRE(out.good());
}

}  // namespace settings_test
