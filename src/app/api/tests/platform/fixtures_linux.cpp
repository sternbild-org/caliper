#include "fixtures.h"

namespace api_test {
std::filesystem::path app_executable(const char* exe) { return exe; }
Rebuild rebuild_fixture() { return nullptr; }
}
