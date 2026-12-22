#include "core/commands/tests/permission_fixture.h"
#include <doctest/doctest.h>

namespace permission_fixture {

// A new file uses the access control list of its parent directory.
void make_private(const std::string&) {}

void check_saved_file(const std::string& path) {
    CHECK(std::filesystem::is_regular_file(path));
}

}  // namespace permission_fixture
