#include "core/workspace/tests/workspace_fixture.h"

#include <cstdio>
#include <string>

namespace caliper_workspace::tests {

TEST_CASE_FIXTURE(Workspace, "read_regular accepts the exact limit and refuses a larger file") {
    const std::string bytes{'a', '\0', 'b'};
    REQUIRE_FALSE(write_regular(root, "data", bytes));
    std::string text = "unchanged";
    CHECK(read_regular(root, "data", bytes.size() - 1, text) == std::errc::file_too_large);
    CHECK(text == "unchanged");
    REQUIRE_FALSE(read_regular(root, "data", bytes.size(), text));
    CHECK(text == bytes);
}

TEST_CASE_FIXTURE(Workspace, "write_regular replaces the complete contents for either access mode") {
    for (const auto access : {FileAccess::workspace, FileAccess::owner}) {
        REQUIRE_FALSE(write_regular(root, "nested/file", "old contents", access));
        REQUIRE_FALSE(write_regular(root, "nested/file", "new", access));
        check_contents("nested/file", "new");
    }
}

TEST_CASE_FIXTURE(Workspace, "copy_regular publishes the stream only if the copy succeeds") {
    REQUIRE_FALSE(write_regular(root, "source", "ab"));
    REQUIRE_FALSE(write_regular(root, "target", "old"));
    const auto copy = [](std::FILE* in, std::FILE* out, std::uintmax_t size) {
        CHECK(size == 2);
        return std::fputc(std::fgetc(in), out) == 'a' && std::fputc(std::fgetc(in), out) == 'b';
    };
    CHECK(copy_regular(root, "source", root, "target", [](auto, auto out, auto) {
        std::fputc('x', out);
        return false;
    }) == std::errc::io_error);
    check_contents("target", "old");
    REQUIRE_FALSE(copy_regular(root, "source", root, "target", copy));
    check_contents("target", "ab");
}

TEST_CASE_FIXTURE(Workspace, "append_private needs an existing file and preserves its prefix") {
    CHECK(append_private(root, "log", "first") == std::errc::no_such_file_or_directory);
    CHECK_FALSE(fs::exists(root / "log"));
    REQUIRE_FALSE(write_regular(root, "log", "first", FileAccess::owner));
    REQUIRE_FALSE(append_private(root, "log", "second"));
    check_contents("log", "firstsecond");
}

TEST_CASE_FIXTURE(Workspace, "move_directory moves its contents to the new name") {
    REQUIRE_FALSE(write_regular(root, "before/data", "saved"));
    REQUIRE_FALSE(move_directory(root, "before", "after"));
    CHECK_FALSE(fs::exists(root / "before"));
    check_contents("after/data", "saved");
}

TEST_CASE_FIXTURE(Workspace, "removal distinguishes regular files and empty directories") {
    REQUIRE_FALSE(write_regular(root, "folder/file", "data"));
    CHECK(remove_empty_directory(root, "folder"));
    CHECK(remove_regular(root, "folder"));
    CHECK(remove_empty_directory(root, "folder/file"));
    REQUIRE_FALSE(remove_regular(root, "folder/file"));
    CHECK_FALSE(fs::exists(root / "folder/file"));
    REQUIRE_FALSE(remove_empty_directory(root, "folder"));
    CHECK_FALSE(fs::exists(root / "folder"));
}

TEST_CASE_FIXTURE(Workspace, "discard_stage removes only the selected stage") {
    fs::path first, second;
    REQUIRE_FALSE(make_stage(root, first));
    REQUIRE_FALSE(make_stage(root, second));
    REQUIRE_FALSE(discard_stage(root, first));
    CHECK_FALSE(fs::exists(root / first));
    CHECK(fs::is_directory(root / second));
}

TEST_CASE_FIXTURE(Workspace, "cleanup after an interrupted save preserves a folder without the owner marker") {
    fs::path stage;
    REQUIRE_FALSE(make_stage(root, stage));
    REQUIRE_FALSE(write_regular(root, stage / kStageFiles / "piece", "partial"));
    fs::path other;
    REQUIRE_FALSE(make_stage(root, other));
    REQUIRE(fs::remove(root / other / ".caliper-owner"));
    REQUIRE_FALSE(write_regular(root, other / "notes", "keep"));
    REQUIRE_FALSE(clean_instrument_staging(root));
    CHECK_FALSE(fs::exists(root / stage));
    CHECK(fs::is_regular_file(root / other / "notes"));
}

TEST_CASE_FIXTURE(Workspace, "NoWait reports a busy workspace until the first handle closes") {
    std::error_code ec;
    WorkspaceLock::NoWait no_wait;
    {
        WorkspaceLock first(root, ec);
        REQUIRE_FALSE(ec);
        WorkspaceLock second(root, ec);
        CHECK(ec == std::errc::resource_unavailable_try_again);
    }
    WorkspaceLock next(root, ec);
    CHECK_FALSE(ec);
}

}  // namespace caliper_workspace::tests
