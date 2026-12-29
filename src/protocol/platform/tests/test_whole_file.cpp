// Separate opens on each side of a rename must see complete versions.
#include "protocol/platform/whole_file.h"
#include "support/test_temp.h"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {
namespace fs = std::filesystem;

struct Folder {
    fs::path path = caliper_test::unique_temp_path("whole-file");
    Folder() { fs::create_directory(path); }
    ~Folder() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

using caliper::WholeFile;

TEST_CASE("whole file: each reader sees the last complete publication") {
    Folder folder;
    const auto target = folder.path / "document";
    std::ofstream(target) << "old content";
    using namespace std::string_literals;
    const auto bytes = "new\0content"s;
    WholeFile first(target, bytes);
    REQUIRE(first.state() == WholeFile::State::ready);
    CHECK(read(first.temporary_path()) == bytes);
    CHECK(read(target) == "old content");
    WholeFile second(target, "another version");
    REQUIRE(second.state() == WholeFile::State::ready);
    CHECK(first.temporary_path() != second.temporary_path());
    CHECK(read(target) == "old content");
    REQUIRE_FALSE(first.publish());
    CHECK(read(target) == bytes);
    REQUIRE_FALSE(second.publish());
    CHECK(read(target) == "another version");
    CHECK_FALSE(fs::exists(first.temporary_path()));
    CHECK_FALSE(fs::exists(second.temporary_path()));
}

TEST_CASE("whole file: a rename replaces a symbolic link with an ordinary file") {
    Folder folder;
    const auto source = folder.path / "source";
    const auto target = folder.path / "document";
    std::ofstream(source) << "untouched";
    fs::create_symlink(source, target);
    WholeFile file(target, "replacement");
    REQUIRE_FALSE(file.publish());
    CHECK_FALSE(fs::is_symlink(target));
    CHECK(read(target) == "replacement");
    CHECK(read(source) == "untouched");
    CHECK(fs::status(target).permissions() == fs::status(source).permissions());
}

TEST_CASE("whole file: a refused replacement removes only the new file") {
    Folder folder;
    const auto target = folder.path / "directory";
    fs::create_directory(target);
    fs::path temporary;
    {
        WholeFile file(target, "new");
        temporary = file.temporary_path();
        REQUIRE(file.state() == WholeFile::State::ready);
        CHECK(file.publish());
    }
    CHECK(fs::is_directory(target));
    CHECK_FALSE(fs::exists(temporary));
}

TEST_CASE("whole file: a missing parent prevents publication") {
    Folder folder;
    const auto target = folder.path / "absent" / "document";
    WholeFile file(target, "new");
    CHECK(file.state() == WholeFile::State::open_failed);
    CHECK(file.publish());
    CHECK(fs::is_empty(folder.path));
}

}  // namespace
