// Locates the app executable for API tests on each supported platform.
#pragma once
#include <filesystem>

namespace api_test {
std::filesystem::path app_executable(const char* exe);
}
