// Each test creates its files in a separate directory under the test target.
#pragma once

#include <filesystem>
#include <string>

namespace alive_test {

namespace fs = std::filesystem;

fs::path fresh_test_dir(const std::string& name);
void write_bytes(const fs::path& p, const std::string& content);
void append_bytes(const fs::path& p, const std::string& content);
std::string read_text(const fs::path& p);

}  // namespace alive_test
