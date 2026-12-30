#include "core/workspace/tests/workspace_fixture.h"

#include <fstream>

namespace caliper_workspace::tests {

TEST_CASE_FIXTURE(Workspace, "only workspace documents follow the ordinary file creation mask") {
    std::ofstream(root / "ordinary") << "reference";
    REQUIRE_FALSE(write_regular(root, "document", "data", FileAccess::workspace));
    REQUIRE_FALSE(write_regular(root, "log", "data", FileAccess::owner));
    CHECK(fs::status(root / "document").permissions() == fs::status(root / "ordinary").permissions());
    const auto others = fs::perms::group_all | fs::perms::others_all;
    CHECK((fs::status(root / "log").permissions() & others) == fs::perms::none);
}

TEST_CASE_FIXTURE(Workspace, "workspace operations refuse a link in the last name or a parent folder") {
    Workspace outside;
    REQUIRE_FALSE(write_regular(outside.root, "file", "original", FileAccess::owner));
    REQUIRE_FALSE(write_regular(outside.root, ".caliper-files.lock", ""));
    REQUIRE_FALSE(ensure_directory(outside.root, "empty"));
    fs::path file, dir, lock_folder;
    SUBCASE("last name") {
        file = "file";
        dir = "empty";
        fs::create_symlink(outside.root / file, root / file);
        fs::create_directory_symlink(outside.root / dir, root / dir);
        fs::create_symlink(outside.root / ".caliper-files.lock", root / ".caliper-files.lock");
    }
    SUBCASE("parent folder") {
        lock_folder = "link";
        file = lock_folder / "file";
        dir = lock_folder / "empty";
        fs::create_directory_symlink(outside.root, root / lock_folder);
    }
    std::string text;
    CHECK(read_regular(root, file, fs::file_size(outside.root / "file"), text));
    CHECK(write_regular(root, file, "changed"));
    CHECK(append_private(root, file, "extra"));
    const auto copy = [](auto, auto, auto) { return true; };
    CHECK(copy_regular(root, file, root, "copy", copy));
    CHECK_FALSE(fs::exists(root / "copy"));
    CHECK(copy_regular(outside.root, "file", root, file, copy));
    CHECK(ensure_directory(root, dir));
    CHECK(move_directory(root, dir, "moved"));
    CHECK(remove_regular(root, file));
    CHECK(remove_empty_directory(root, dir));
    std::error_code ec;
    WorkspaceLock lock(root, ec, lock_folder);
    CHECK(ec);
    CHECK(fs::is_symlink(root / (lock_folder.empty() ? file : lock_folder)));
    outside.check_contents("file", "original");
    CHECK(fs::is_directory(outside.root / "empty"));
}

TEST_CASE_FIXTURE(Workspace, "a link cannot redirect staging or cleanup to another workspace") {
    Workspace outside;
    fs::path stage;
    REQUIRE_FALSE(make_stage(outside.root, stage));
    const auto staging = stage.parent_path();
    SUBCASE("linked staging folder") {
        fs::create_directory(root / staging.parent_path());
        fs::create_directory_symlink(outside.root / staging, root / staging);
    }
    SUBCASE("linked instruments folder") {
        fs::create_directory_symlink(outside.root / staging.parent_path(), root / staging.parent_path());
    }
    fs::path next;
    CHECK(make_stage(root, next));
    CHECK(clean_instrument_staging(root));
    CHECK_FALSE(fs::exists(outside.root / next));
    CHECK(fs::is_directory(outside.root / stage));
}

}  // namespace caliper_workspace::tests
