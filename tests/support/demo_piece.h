// The script of a demo piece, in the version that the demo pins. Each piece folder of the demo holds one version.
#pragma once

#include <doctest/doctest.h>

#include <filesystem>
#include <string>

namespace caliper_test {

inline std::filesystem::path demo_piece(const std::string& name) {
    std::filesystem::path version;
    for (const auto& entry : std::filesystem::directory_iterator(
             std::filesystem::path(CALIPER_TEST_SOURCE_ROOT) / "examples" / "mnist" / "pieces" / name))
        if (entry.is_directory()) {
            REQUIRE_MESSAGE(version.empty(), name << " has more than one version");
            version = entry.path();
        }
    REQUIRE_MESSAGE(!version.empty(), name << " has no version");
    return version / "ui.luau";
}

}  // namespace caliper_test
