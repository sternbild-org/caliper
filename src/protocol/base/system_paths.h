// The OS supplies the data directory and install paths for app path lookup.
#pragma once

#include <filesystem>

namespace caliper::platform {

// A missing optional location gives an empty path.
std::filesystem::path app_data_dir();
std::filesystem::path plugins(const std::filesystem::path& executable_dir);
std::filesystem::path installed_runtime();
std::filesystem::path bundle_runtime(const std::filesystem::path& executable_dir);
std::filesystem::path venv_python();

}  // namespace caliper::platform
