#include "commands/piece_fixture.h"
#include "support/platform/test_proc_posix.h"
TEST_CASE("pieces: a link anywhere in the pieces folder is refused, and nothing outside is read or removed") {
    std::string ws;
    auto s = piece_session("piece_links", &ws);
    ok(*s, "piece.update", {{"piece", uv_field()}});
    const std::string outside = fresh_dir("piece_links_outside");
    write_text(outside + "/secret.wgsl", "fn secret() {}\n");
    // A piece folder that is a link to a copy outside the workspace.
    fs::create_directories(outside + "/copy");
    fs::copy(ws + "/pieces/uv_field/1", outside + "/copy/1", fs::copy_options::recursive);
    fs::create_directory_symlink(outside + "/copy", ws + "/pieces/linked");
    const blueprint::Blueprint empty;
    CHECK(find_piece(test_library(), ws, empty, blueprint::PieceFrom::workspace, "linked", 1).error.code ==
          "piece.bad_path");
    // A version folder that is a link.
    fs::create_directory_symlink(outside + "/copy/1", ws + "/pieces/uv_field/7");
    CHECK(find_piece(test_library(), ws, empty, blueprint::PieceFrom::workspace, "uv_field", 7).error.code ==
          "piece.bad_path");
    CHECK(err(*s, "piece.show", {{"name", "uv_field"}, {"version", 7}}) == "piece.bad_path");
    // A file of a version that is a link to a file outside.
    fs::create_directories(ws + "/pieces/uv_field/8");
    fs::copy(ws + "/pieces/uv_field/1/piece.toml", ws + "/pieces/uv_field/8/piece.toml");
    fs::create_symlink(outside + "/secret.wgsl", ws + "/pieces/uv_field/8/draw.wgsl");
    CHECK(err(*s, "piece.show", {{"name", "uv_field"}, {"version", 8}}) == "piece.bad_path");
    // A link in the sample folder.
    fs::create_directories(ws + "/pieces/uv_field/9/sample");
    fs::copy(ws + "/pieces/uv_field/1/piece.toml", ws + "/pieces/uv_field/9/piece.toml");
    fs::copy(ws + "/pieces/uv_field/1/draw.wgsl", ws + "/pieces/uv_field/9/draw.wgsl");
    fs::create_symlink(outside + "/secret.wgsl", ws + "/pieces/uv_field/9/sample/w.bin");
    CHECK(err(*s, "piece.show", {{"name", "uv_field"}, {"version", 9}}) == "piece.bad_path");
    // Removing a version removes the link, never the file it names.
    fs::remove(ws + "/pieces/uv_field/7");
    ok(*s, "piece.remove", {{"name", "uv_field"}, {"version", 9}});
    CHECK(!fs::exists(ws + "/pieces/uv_field/9"));
    CHECK(fs::exists(outside + "/secret.wgsl"));
    CHECK(err(*s, "piece.remove", {{"name", "linked"}, {"version", 1}}) == "piece.bad_path");
    CHECK(fs::exists(outside + "/copy/1/draw.wgsl"));
    // A cleanup that cannot unlink a child must still remove the whole public version.
    ok(*s, "piece.update", {{"piece", uv_field("retired")}});
    fs::path locked = fs::path(ws) / "pieces/retired/1/locked";
    fs::create_directory(locked);
    write_text((locked / "child").string(), "retained");
    fs::permissions(locked, fs::perms::owner_read | fs::perms::owner_exec);
    ok(*s, "piece.remove", {{"name", "retired"}, {"version", 1}});
    CHECK_FALSE(fs::exists(locked.parent_path()));
    CHECK(err(*s, "piece.show", {{"name", "retired"}, {"version", 1}}) == "piece.not_found");
    // Restore test-directory permissions if the operating system denied cleanup.
    for (const auto& entry : fs::directory_iterator(fs::path(ws) / "pieces")) {
        auto child = entry.path() / "removed/locked";
        if (fs::is_directory(child)) fs::permissions(child, fs::perms::owner_all);
    }
    // The pieces folder itself as a link.
    const std::string ws2 = fresh_dir("piece_links_root") + "/workspace";
    fs::create_directories(ws2);
    fs::create_directory_symlink(outside + "/copy", ws2 + "/pieces");
    auto s2 = open_session(caliper_ui::luau_checks(), ws2);
    CHECK(err(*s2, "piece.show", {{"name", "uv_field"}, {"from", "workspace"}}) == "piece.bad_path");
    CHECK(err(*s2, "piece.update", {{"piece", uv_field()}}) == "piece.bad_path");
    CHECK(!fs::exists(outside + "/copy/uv_field"));
}

TEST_CASE("pieces: a write that fails at the close makes no version") {
    std::string ws;
    auto s = piece_session("piece_late_failure", &ws);
    ok(*s, "piece.update", {{"piece", uv_field()}});
    json second = uv_field();
    second["description"] = "The second version";
    CommandResult result;
    {
        const caliper_test::FileSizeLimit limit(8);
        result = invoke(*s, "piece.update", {{"piece", second}});
    }
    CHECK(result.error.code == "piece.bad_path");
    CHECK_FALSE(fs::exists(ws + "/pieces/uv_field/2"));
    // The staging folder is gone, and the next write makes the version.
    std::set<std::string> names;
    for (const auto& entry : fs::directory_iterator(ws + "/pieces/uv_field")) names.insert(entry.path().filename().string());
    CHECK(names == std::set<std::string>{"1"});
    CHECK(ok(*s, "piece.update", {{"piece", second}})["version"] == 2);
}
