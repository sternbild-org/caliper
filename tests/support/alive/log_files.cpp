// Each test creates its files in a separate directory under the test target.
#include "support/alive/log_files.h"

#include <doctest/doctest.h>

#include <fstream>
#include <sstream>
#include <system_error>

namespace alive_test {

fs::path fresh_test_dir(const std::string& name) {
    const fs::path dir = fs::path(CALIPER_ALIVE_TEST_TMP) / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void write_bytes(const fs::path& p, const std::string& content) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    REQUIRE(out.good());
}

void append_bytes(const fs::path& p, const std::string& content) {
    std::ofstream out(p, std::ios::binary | std::ios::app);
    REQUIRE(out.is_open());
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    REQUIRE(out.good());
}

std::string read_text(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    REQUIRE(in.is_open());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

}  // namespace alive_test
