// POSIX permits unprivileged link creation. Test each loader path at that boundary.
#include <core/loaders/paths.h>
#include <core/loaders/python_loader.h>
#include <core/loaders/store.h>
#include "support/builder/loader_records.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "core/loaders/tests/store_fixture.h"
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
    r = f.db->query("SELECT * FROM read_csv(" + sql_literal(f.ws + "/link.csv") + ")", 10, 0);
    CHECK(r.error.code == "loader.path_not_allowed");
}

TEST_CASE("a broken link to a loader recipe preserves its rows and kept outputs") {
    const std::string ws = fresh_dir("broken_loader_link");
    const fs::path recipe = fs::path(ws) / "loaders/weights.loader.toml";
    write_text(recipe.string(),
               "caliper_loader = 0\n[loader]\nid = 'weights'\n[input]\npath = 'input.bin'\nreader = 'python'\n"
               "[reader]\nscript = 'load.py'\n[[output]]\nname = 'weights'\ntensor = 'weights'\n");

    // The first open reads the kept run without a Python process.
    const std::string kept = ws + "/loader-outputs/weights/run-1/";
    const auto bytes = make_npy("{'descr': '<f4', 'fortran_order': False, 'shape': (2,), }",
                                raw(std::vector<float>{1.5f, 2.5f}));
    PythonOutput output;
    output.name = "weights";
    output.kind = "tensor";
    output.file = "weights.npy";
    output.bytes = bytes.size();
    output.dtype = DType::f32;
    output.shape = std::vector<int64_t>{2};
    write_bytes(kept + output.file, bytes);
    write_text(kept + "manifest.json", PythonManifest{{output}, {}}.to_json().dump());

    auto rows = [&](LoaderStore& store) {
        const auto loaders = store.list();
        const auto sources = store.sources();
        REQUIRE(loaders.size() == 1);
        CHECK(loaders.front().last_status == "ok");
        REQUIRE(sources.size() == 1);
        CHECK(sources.front().data_file == kept + output.file);
        return std::make_pair(loaders.front(), sources.front());
    };
    std::pair<LoaderRecord, LoadedSource> before;
    {
        auto store = store_test::open_store(ws);
        before = rows(*store);
    }
    const auto manifest = read_bytes(kept + "manifest.json");

    const fs::path saved = fs::path(ws) / "saved.toml";
    const fs::path target = fs::path(ws) / "target.toml";
    fs::rename(recipe, saved);
    fs::create_symlink(target, recipe);
    {
        StoreOpen opened = LoaderStore::open(ws);
        CHECK_FALSE(opened.store);
        CHECK(opened.error.code == "loader.io");
        CHECK(opened.error.where == recipe.u8string());
    }

    fs::rename(saved, target);
    auto store = store_test::open_store(ws);
    CHECK(read_bytes(kept + "manifest.json") == manifest);
    CHECK(read_bytes(kept + output.file) == bytes);
    const auto after = rows(*store);
    caliper_test::check_loader_row(after.first, before.first);
    caliper_test::check_loader_row(after.second, before.second);
}
