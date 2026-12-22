// The whole-file helper (protocol/platform/whole_file.h): a reader finds the old
// file or the new file, and a failed write leaves the old file and no new file.
#include "protocol/platform/whole_file_state.h"
#include <doctest/doctest.h>

#include "protocol/platform/whole_file.h"
#include "test_temp.h"

#include <chrono>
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

TEST_CASE("whole file: exclusive publication preserves another writer's file") {
    Folder folder;
    const auto target = folder.path / "settings.json";
    {
        caliper::WholeFile first, second;
        REQUIRE_FALSE(first.create(target, caliper::FileDurability::process));
        REQUIRE_FALSE(second.create(target, caliper::FileDurability::process));
        REQUIRE(std::fputs("first", first.stream()) >= 0);
        REQUIRE(std::fputs("second", second.stream()) >= 0);
        REQUIRE_FALSE(second.finish());
        CHECK_FALSE(fs::exists(target));
        REQUIRE_FALSE(first.publish_new());
        CHECK(second.publish_new());
    }
    CHECK(read_text(target) == "first");
    CHECK(entries(folder.path) == 1);
}

TEST_CASE("whole file: a staged directory cannot replace an existing directory") {
    Folder folder;
    const auto stage = folder.path / "stage";
    const auto target = folder.path / "version";
    fs::create_directory(stage);
    fs::create_directory(target);
    CHECK(caliper::publish_new_entry(stage, target));
    CHECK(fs::is_directory(stage));
    fs::remove(target);
    REQUIRE_FALSE(caliper::publish_new_entry(stage, target));
    CHECK(fs::is_directory(target));
    CHECK_FALSE(fs::exists(stage));
}

TEST_CASE("whole file: replacement during a read leaves the open handle on the old file") {
    Folder folder;
    const auto target = folder.path / "link.txt";
    REQUIRE_FALSE(caliper::write_whole_file(target, "old", caliper::FileDurability::process));
    std::unique_ptr<std::FILE, decltype(&std::fclose)> reader(caliper::open_shared_reader(target), &std::fclose);
    REQUIRE(reader);
    CHECK(std::fgetc(reader.get()) == 'o');
    REQUIRE_FALSE(caliper::write_whole_file(target, "new", caliper::FileDurability::process));
    CHECK(std::fgetc(reader.get()) == 'l');
    CHECK(std::fgetc(reader.get()) == 'd');
    std::string text;
    REQUIRE_FALSE(caliper::read_whole_file(target, 3, text));
    CHECK(text == "new");
}

TEST_CASE("whole file: the bounded reader never returns a prefix") {
    Folder folder;
    const auto target = folder.path / "link.txt";
    const std::string contents = "a complete link";
    REQUIRE_FALSE(caliper::write_whole_file(target, contents, caliper::FileDurability::process));
    std::string result;
    CHECK(caliper::read_whole_file(target, contents.size() - 1, result) == std::errc::file_too_large);
    CHECK(result.empty());
    REQUIRE_FALSE(caliper::read_whole_file(target, contents.size(), result));
    CHECK(result == contents);
}

TEST_CASE("whole file: only a regular stage older than the process is removed") {
    Folder folder;
    const auto old = folder.path / ".state.json.0123456789abcdef.tmp";
    const auto live = folder.path / ".state.json.0123456789abcdee.tmp";
    const auto other = folder.path / ".state.json.0123456789abcdeG.tmp";
    const auto dir = folder.path / ".state.json.0123456789abcded.tmp";
    const auto start = caliper::publication_start;
    for (const auto& path : {old, live, other}) std::ofstream(path) << "content";
    fs::create_directory(dir);
    for (const auto& path : {old, other, dir}) fs::last_write_time(path, start - std::chrono::hours(1));
    fs::last_write_time(live, start + std::chrono::hours(1));
    caliper::remove_old_stages(folder.path, start);
    CHECK_FALSE(fs::exists(old));
    CHECK(fs::exists(live));
    CHECK(fs::exists(other));
    CHECK(fs::is_directory(dir));
}
