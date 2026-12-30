#pragma once
// Each case owns one temporary workspace and removes it when the case ends.
#include "core/workspace/workspace_files.h"
#include "support/test_temp.h"

#include <doctest/doctest.h>
#include <filesystem>
#include <string>
#include <system_error>

namespace caliper_workspace::tests {
namespace fs = std::filesystem;

struct Workspace {
    const fs::path root = caliper_test::unique_temp_path("caliper-workspace");

    Workspace() { REQUIRE(fs::create_directory(root)); }
    void check_contents(const fs::path& file, const std::string& expected) const {
        std::string actual;
        REQUIRE_FALSE(read_regular(root, file, expected.size(), actual));
        CHECK(actual == expected);
    }

    ~Workspace() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};
}  // namespace caliper_workspace::tests
