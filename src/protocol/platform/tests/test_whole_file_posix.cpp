// The whole-file helper on POSIX: a reader that opened the old file keeps the old
// content, and a private file has mode 0600 from its creation.
#include <doctest/doctest.h>

#include "protocol/platform/whole_file.h"
#include "test_temp.h"

#include <filesystem>
#include <string>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

struct Folder {
    fs::path path = caliper_test::unique_temp_path("caliper-whole-file-posix");
    Folder() { fs::create_directories(path); }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::string read_all(int fd) {
    std::string text;
    char buffer[64];
    for (ssize_t n; (n = ::read(fd, buffer, sizeof buffer)) > 0;) text.append(buffer, static_cast<std::size_t>(n));
    return text;
}

}  // namespace

TEST_CASE("whole file: a reader of the old file keeps the old content after the rename") {
    Folder folder;
    const fs::path target = folder.path / "link.txt";
    REQUIRE_FALSE(caliper::write_whole_file(target, "http://old", caliper::FileDurability::process));
    const int reader = ::open(target.c_str(), O_RDONLY | O_CLOEXEC);
    REQUIRE(reader >= 0);
    REQUIRE_FALSE(caliper::write_whole_file(target, "http://new", caliper::FileDurability::process));
    CHECK(read_all(reader) == "http://old");
    ::close(reader);
    const int later = ::open(target.c_str(), O_RDONLY | O_CLOEXEC);
    REQUIRE(later >= 0);
    CHECK(read_all(later) == "http://new");
    ::close(later);
}

TEST_CASE("whole file: owner access gives mode 0600 to the new file") {
    Folder folder;
    const fs::path target = folder.path / "api.json";
    REQUIRE_FALSE(caliper::write_whole_file(target, "{}", caliper::FileDurability::process, caliper::FileAccess::owner));
    struct stat info {};
    REQUIRE(::stat(target.c_str(), &info) == 0);
    CHECK((info.st_mode & 0777) == 0600);
}

TEST_CASE("whole file: a link at the target is replaced and its destination keeps its content") {
    Folder folder;
    const fs::path elsewhere = folder.path / "elsewhere";
    const fs::path target = folder.path / "hub.json";
    REQUIRE_FALSE(caliper::write_whole_file(elsewhere, "untouched", caliper::FileDurability::process));
    fs::create_symlink(elsewhere, target);
    REQUIRE_FALSE(caliper::write_whole_file(target, "new", caliper::FileDurability::process));
    CHECK_FALSE(fs::is_symlink(target));
    const int fd = ::open(elsewhere.c_str(), O_RDONLY | O_CLOEXEC);
    REQUIRE(fd >= 0);
    CHECK(read_all(fd) == "untouched");
    ::close(fd);
}
