#pragma once
#include <filesystem>

namespace api_test {
std::filesystem::path app_executable(const char* exe);
// Only a build with an isolated instrument process has a replacement library.
using Rebuild = void (*)(const std::filesystem::path& build, const std::filesystem::path& fixtures);
Rebuild rebuild_fixture();
}
