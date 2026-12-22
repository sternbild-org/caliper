// The whole-file helper (protocol/platform/whole_file.h): a reader finds the old
// file or the new file, and a failed write leaves the old file and no new file.
#include <doctest/doctest.h>

#include "protocol/platform/whole_file.h"
#include "test_temp.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace fs = std::filesystem;

namespace {

std::string read_text(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// The names in the folder, thus a new file that stays behind shows up.
std::size_t entries(const fs::path& folder) {
    return static_cast<std::size_t>(std::distance(fs::directory_iterator(folder), fs::directory_iterator()));
}

struct Folder {
    fs::path path = caliper_test::unique_temp_path("caliper-whole-file");
    Folder() { fs::create_directories(path); }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

}  // namespace

TEST_CASE("whole file: a reader still sees the old file after a partial write and flush") {
    Folder folder;
    const auto target = folder.path / "link.txt";
    REQUIRE_FALSE(caliper::write_whole_file(target, "old", caliper::FileDurability::process));
    auto fill = [&](std::FILE* out) {
        if (std::fputs("first", out) < 0 || std::fflush(out) != 0) return false;
        CHECK(read_text(target) == "old");
        return std::fputs(" last", out) >= 0;
    };
    REQUIRE_FALSE(caliper::write_whole_file(target, fill, caliper::FileDurability::process));
    CHECK(read_text(target) == "first last");
}

TEST_CASE("whole file: the new content replaces the old file and no new file stays") {
    Folder folder;
    const fs::path target = folder.path / "api.json";
    REQUIRE_FALSE(caliper::write_whole_file(target, "old", caliper::FileDurability::process));
    REQUIRE_FALSE(caliper::write_whole_file(target, "new content", caliper::FileDurability::disk));
    CHECK(read_text(target) == "new content");
    CHECK(entries(folder.path) == 1);
}

TEST_CASE("whole file: a failed fill keeps the old file and removes the new file") {
    Folder folder;
    const fs::path target = folder.path / "settings.json";
    REQUIRE_FALSE(caliper::write_whole_file(target, "kept", caliper::FileDurability::disk));
    const auto error = caliper::write_whole_file(
        target,
        [](std::FILE* out) {
            std::fputs("half", out);
            return false;
        },
        caliper::FileDurability::disk);
    CHECK(error);
    CHECK(read_text(target) == "kept");
    CHECK(entries(folder.path) == 1);
}

TEST_CASE("whole file: a missing folder is an error, and the helper creates no folder") {
    Folder folder;
    const fs::path target = folder.path / "absent" / "hub.json";
    CHECK(caliper::write_whole_file(target, "text", caliper::FileDurability::process));
    CHECK_FALSE(fs::exists(target.parent_path()));
}
