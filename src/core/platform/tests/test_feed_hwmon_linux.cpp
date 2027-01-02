#include "core/platform/feed_hwmon_linux.h"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace {
namespace fs = std::filesystem;
using namespace caliper_host::hwmon;

TEST_CASE("Linux fan selection keeps one tachometer and omits failed reads") {
    auto pattern = (fs::temp_directory_path() / "caliper-hwmon-XXXXXX").string();
    REQUIRE(mkdtemp(pattern.data()) != nullptr);
    struct Tree {
        fs::path root;
        ~Tree() { std::error_code error; fs::remove_all(root, error); }
    } tree{pattern};
    const auto chip = tree.root / "hwmon0";
    CHECK(find_fan(chip).empty());
    fs::create_directory(chip);
    std::ofstream(chip / "fan_input") << "42\n";
    std::ofstream(chip / "temp1_input") << "25000\n";
    const auto speed = chip / "fan1_input";
    const auto fault = chip / "fan1_fault";
    std::ofstream(speed) << "1250\n";
    std::ofstream(fault) << "1\n";
    CHECK(find_fan(tree.root).empty());

    std::ofstream(fault) << "0\n";
    std::ofstream(chip / "fan2_input") << "2300\n";
    const auto input = find_fan(tree.root);
    REQUIRE(input == speed);
    CHECK(fan_speed(input) == 1250);
    std::ofstream(fault) << "bad\n";
    CHECK_FALSE(fan_speed(input));
    fs::remove(fault);
    std::ofstream(speed) << "0\n";
    CHECK(fan_speed(input) == 0);
    std::ofstream(speed) << "12rpm\n";
    CHECK_FALSE(fan_speed(input));
    fs::remove(speed);
    CHECK_FALSE(fan_speed(input));
    CHECK(find_fan(tree.root) == chip / "fan2_input");
}
} // namespace
