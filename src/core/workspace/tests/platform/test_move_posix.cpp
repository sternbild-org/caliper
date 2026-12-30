// Exercise the same directory move on volumes with and without exclusive rename.
#include "core/workspace/platform/handles_posix.h"
#include "core/workspace/workspace_files.h"
#include "support/test_temp.h"
#include <doctest/doctest.h>
#include <cerrno>
#include <fstream>
#include <string_view>

namespace {
constexpr auto unsupported = "first-save-unsupported";
constexpr auto occupied = "first-save-occupied";
constexpr auto empty = "first-save-empty";
constexpr auto link_name = "first-save-link";
constexpr auto denied = "first-save-denied";
constexpr auto child = "first-save-child";
}  // namespace

namespace caliper_workspace::files {
int test_rename_exclusive(int source, const char* from, int target, const char* to) {
    const std::string_view name(to);
    if (name == denied) {
        errno = EACCES;
    } else if (name == unsupported || name == occupied || name == empty || name == link_name || name == child) {
        errno = ENOTSUP;
    } else {
        return rename_exclusive(source, from, target, to);
    }
    return -1;
}
}  // namespace caliper_workspace::files

namespace {
namespace fs = std::filesystem;
using caliper_workspace::move_directory;

struct Stage {
    fs::path root = caliper_test::unique_temp_path("workspace-move");
    Stage() {
        fs::create_directories(root / "stage");
        std::ofstream(root / "stage/new") << "new";
    }
    ~Stage() { fs::remove_all(root); }
};

TEST_CASE("workspace: an unused name receives the whole folder") {
    for (const auto* name : {"native", unsupported}) {
        CAPTURE(name);
        Stage stage;
        REQUIRE_FALSE(move_directory(stage.root, "stage", name));
        CHECK(fs::is_regular_file(stage.root / name / "new"));
        CHECK_FALSE(fs::exists(stage.root / "stage"));
    }
}

TEST_CASE("workspace: a volume without exclusive rename preserves occupied names") {
    Stage stage;
    const auto& root = stage.root;
    fs::create_directory(root / occupied);
    std::ofstream(root / occupied / "old") << "old";
    CHECK(move_directory(root, "stage", occupied) == std::errc::file_exists);
    CHECK(fs::is_regular_file(root / occupied / "old"));
    fs::create_directory(root / empty);
    CHECK(move_directory(root, "stage", empty) == std::errc::file_exists);
    fs::create_symlink("absent", root / link_name);
    CHECK(move_directory(root, "stage", link_name) == std::errc::file_exists);
    CHECK(fs::is_symlink(root / link_name));
    CHECK(fs::is_regular_file(root / "stage/new"));
}

TEST_CASE("workspace: errors from either rename reach the caller") {
    Stage stage;
    CHECK(move_directory(stage.root, "stage", denied) == std::errc::permission_denied);
    // An ordinary rename cannot put a directory inside itself.
    CHECK(move_directory(stage.root, "stage", fs::path("stage") / child) == std::errc::invalid_argument);
    CHECK(fs::is_regular_file(stage.root / "stage/new"));
}
}  // namespace
