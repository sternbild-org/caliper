// Process paths and environment for the data guard and the install search.
// Paths are values. A missing optional location gives an empty path.
// Read the borrowed environment before any thread changes it.
#pragma once

#include <filesystem>

namespace caliper::platform {
std::filesystem::path app_data_dir();
char** environment();
std::filesystem::path plugins(const std::filesystem::path& executable_dir);
std::filesystem::path installed_runtime();
std::filesystem::path bundle_runtime(const std::filesystem::path& executable_dir);
std::filesystem::path venv_python();
}  // namespace caliper::platform
