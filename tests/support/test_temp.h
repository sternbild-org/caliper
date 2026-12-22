#pragma once
// A path of its own under the system's temporary folder for one test run:
// <name>-<pid>-<random>. The temporary folder is shared by every process of the
// user, so a fixed name is shared too: two runs of a suite at the same time
// (two build folders, two checkouts, ctest -j) would delete and overwrite one
// another's files there. Nothing is created; the caller makes and removes it.
#include <filesystem>
#include <string>

namespace caliper_test {
std::filesystem::path unique_temp_path(const std::string& name);
}  // namespace caliper_test
