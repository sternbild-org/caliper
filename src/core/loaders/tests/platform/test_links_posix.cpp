// POSIX permits unprivileged link creation. Test each loader path at that boundary.
#include <core/loaders/paths.h>

#include <doctest/doctest.h>

#include <filesystem>

#include "core/loaders/tests/test_formats.h"
#include "core/loaders/tests/tabular_fixture.h"
namespace fs = std::filesystem;

TEST_CASE("loader glob and path checks reject links outside the workspace") {
    const std::string root = fresh_dir("link_paths");
    const std::string ws = root + "/ws";
    for (const char* f : {"a.csv", "b.csv", ".hidden.csv", "sub/c.csv", "deep/x/y/z.csv", "notes.txt"}) {
        write_text(ws + "/" + f, "x\n1\n");
    }
    write_text(root + "/outside/secret.csv", "s\n1\n");
    write_text(root + "/granted/g.csv", "g\n1\n");
    write_text(root + "/granted_file.csv", "g\n1\n");
    write_text(root + "/ws-sibling/s.csv", "s\n1\n");
    AllowedRoots roots{ws, {root + "/granted"}, {root + "/granted_file.csv"}};

    auto files = [&](const std::string& pattern, const GlobLimits& limits = {}) {
        ExpandResult r = expand_input(pattern, roots, limits);
        REQUIRE_MESSAGE(r.error.ok(), pattern << ": " << r.error.code << " " << r.error.message);
        std::vector<std::string> rel;
        for (const std::string& f : r.files) rel.push_back(display_path(f, ws));
        return rel;
    };
    auto code = [&](const std::string& pattern, const GlobLimits& limits = {}) {
        return expand_input(pattern, roots, limits).error.code;
    };
    fs::create_symlink(root + "/outside/secret.csv", ws + "/link.csv");
    fs::create_directory_symlink(root + "/outside", ws + "/linkdir");
    CHECK(code("link.csv") == "loader.path_not_allowed");
    CHECK(code("*.csv") == "loader.path_not_allowed");  // the link matches the glob
    CHECK(code("linkdir/secret.csv") == "loader.path_not_allowed");
    CHECK(code("linkdir/*.csv") == "loader.path_not_allowed");
    fs::remove(ws + "/link.csv");
    // The ** walk does not enter a linked folder.
    CHECK(files("**/*.csv") == std::vector<std::string>{"a.csv", "b.csv", "deep/x/y/z.csv", "sub/c.csv"});
}

TEST_CASE("a protected file stays protected through links to it or its parent") {
    const std::string root = fresh_dir("protected_links");
    const fs::path settings = fs::path(root) / "settings";
    const fs::path file = settings / "agent-permissions.json";
    write_text(file.string(), "{\"version\": 1}");
    protect_file(file.string());
    // A link to it, a link to its folder with its name, and a hard link.
    const fs::path ws = fs::path(root) / "ws";
    fs::create_directories(ws);
    fs::create_symlink(file, ws / "link.blueprint.toml");
    CHECK(touches_protected_file((ws / "link.blueprint.toml").string()));
    fs::create_directory_symlink(settings, ws / "instruments");
    CHECK(touches_protected_file((ws / "instruments" / "agent-permissions.json").string()));
    CHECK_FALSE(touches_protected_file((ws / "instruments" / "dash" / "dash.blueprint.toml").string()));
    fs::create_hard_link(file, ws / "hard.blueprint.toml");
    CHECK(touches_protected_file((ws / "hard.blueprint.toml").string()));
    // A link to a file that does not exist yet, under a protected name.
    const fs::path later = settings / "side-chat.json";
    protect_file(later.string());
    fs::create_symlink(later, ws / "later.loader.toml");
    CHECK(touches_protected_file((ws / "later.loader.toml").string()));
    // A second spelling of the same folders (on macOS /System/Volumes/Data
    // holds the same /Users): the folder, a link to its parent's spelling,
    // and a file not made yet, by device and inode.
    const fs::path canon = fs::canonical(settings);
    const fs::path alt = fs::path("/System/Volumes/Data") / canon.relative_path();
    std::error_code ec;
    if (fs::exists(alt, ec) && fs::equivalent(alt, canon, ec)) {
        CHECK(touches_protected_file(alt.string()));
        fs::create_directory_symlink(alt.parent_path(), ws / "outputs");
        CHECK(touches_protected_file((ws / "outputs" / "settings").string()));
        CHECK(touches_protected_file((alt / "side-chat.json").string()));
        CHECK(touches_protected_file((alt / "SIDE-CHAT.JSON").string()));
        CHECK_FALSE(touches_protected_file((alt / "other.json").string()));
    } else {
        MESSAGE("No second spelling of the folder on this system.");
    }
}

TEST_CASE("SQL refuses a link outside the workspace") {
    Fixture f("tab_links");
    const std::string outside = f.root + "/outside/secret.csv";
    QueryResult r;
    // A symbolic link inside the workspace that points outside it.
    std::filesystem::create_symlink(outside, f.ws + "/link.csv");
    r = f.db->query("SELECT * FROM read_csv(" + sql_literal(f.ws + "/link.csv") + ")", 10, 5000);
    CHECK(r.error.code == "loader.path_not_allowed");
}
