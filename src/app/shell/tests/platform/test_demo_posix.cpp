#include "commands/demo_support.h"

TEST_CASE("demo update: a move that fails leaves the instrument whole in place and its entries in the list for a retry") {
    RetireFixture f("delete_failed_move");
    REQUIRE(f.publish(f.first));
    const auto listed = bundled_list(f.ws);
    const auto before = folder_bytes(f.ws / "instruments/morph");
    const auto staging = f.ws / "instruments/.staging";
    fs::create_directories(staging);
    fs::permissions(staging, fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace);
    REQUIRE(f.publish(f.second));
    // The update removes its empty staging folder when it ends, also after a move that failed.
    CHECK_FALSE(fs::exists(staging));
    CHECK(folder_bytes(f.ws / "instruments/morph") == before);
    REQUIRE(f.notes.size() == 1);
    CHECK(f.notes[0].first == "demo delete failed");
    CHECK(removed_ids(f.ws).empty());
    const auto after = bundled_list(f.ws);
    for (const auto& [name, digest] : listed)
        if (name.rfind("instruments/morph/", 0) == 0) CHECK(after.at(name) == digest);
    f.notes.clear();
    REQUIRE(f.publish(f.second));
    CHECK_FALSE(fs::exists(f.ws / "instruments/morph"));
    CHECK(f.notes == Notes{{"demo instrument deleted", "instruments/morph"}});
}

TEST_CASE("demo update: a delete that stops early leaves no instrument folder, and the next update removes the rest") {
    RetireFixture f("delete_partial");
    write_text_file(f.first / "instruments/morph/data/rows.txt", "rows\n");
    REQUIRE(f.publish(f.first));
    const auto data = f.ws / "instruments/morph/data";
    fs::permissions(data, fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace);
    REQUIRE(f.publish(f.second));
    fs::permissions(f.ws / "instruments/.staging/caliper-removing-morph/data", fs::perms::owner_all, fs::perm_options::replace);
    CHECK_FALSE(fs::exists(f.ws / "instruments/morph"));
    CHECK(f.notes.size() == 1);
    CHECK(f.notes[0].first == "demo delete incomplete");
    CHECK(removed_ids(f.ws) == std::set<std::string>{"morph"});
    CHECK(lists_folder(bundled_list(f.ws), "instruments/morph"));  // the entries stay until the delete has finished
    REQUIRE(f.publish(f.second));
    CHECK_FALSE(fs::exists(f.ws / "instruments/.staging/caliper-removing-morph"));
    CHECK_FALSE(lists_folder(bundled_list(f.ws), "instruments/morph"));
    CHECK(removed_ids(f.ws) == std::set<std::string>{"morph"});
}

TEST_CASE("demo update: a link or an unreadable file inside the folder keeps the whole instrument") {
    for (const bool link : {true, false}) {
        RetireFixture f(link ? "delete_link" : "delete_unreadable");
        REQUIRE(f.publish(f.first));
        const auto file = f.ws / "instruments/morph/morph.blueprint.toml";
        const auto bytes = read_text_file(file);
        if (link) {
            fs::remove(file);
            fs::create_symlink(f.tmp.path / "elsewhere.toml", file);
        } else {
            fs::permissions(file, fs::perms::none, fs::perm_options::replace);
        }
        REQUIRE(f.publish(f.second));
        if (!link) fs::permissions(file, fs::perms::owner_all, fs::perm_options::replace);
        CHECK(fs::is_directory(f.ws / "instruments/morph"));
        CHECK(fs::is_symlink(file) == link);
        if (!link) CHECK(read_text_file(file) == bytes);
        CHECK(f.notes == Notes{{"demo instrument kept", "instruments/morph"}});
        CHECK(removed_ids(f.ws).empty());
    }
}
TEST_CASE("demo update: a changed folder that cannot move back stays whole in staging, with its entries, and is never deleted") {
    RetireFixture f("delete_staged_stuck");
    REQUIRE(f.publish(f.first));
    write_text_file(f.ws / "instruments/morph/morph.blueprint.toml", "caliper_blueprint = 4\n# my morph\n");
    stage_morph(f);
    const auto staged = f.ws / "instruments/.staging/caliper-removing-morph";
    const auto edited = folder_bytes(staged);
    const auto listed = bundled_list(f.ws);
    for (int round = 0; round < 2; ++round) {
        f.notes.clear();
        fs::permissions(f.ws / "instruments", fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace);
        const bool published = f.publish(f.second);
        fs::permissions(f.ws / "instruments", fs::perms::owner_all, fs::perm_options::replace);
        REQUIRE(published);
        CHECK(folder_bytes(staged) == edited);
        CHECK(removed_ids(f.ws).empty());
        REQUIRE(f.notes.size() == 1);
        CHECK(f.notes[0].first == "demo delete failed");
        const auto after = bundled_list(f.ws);
        for (const auto& [name, digest] : listed)
            if (name.rfind("instruments/morph/", 0) == 0) CHECK(after.at(name) == digest);
    }
}

TEST_CASE("demo update: a link in the staging path cannot redirect the delete") {
    RetireFixture f("delete_staged_link");
    REQUIRE(f.publish(f.first));
    const auto elsewhere = f.tmp.path / "elsewhere";
    fs::create_directories(elsewhere);
    fs::rename(f.ws / "instruments/morph", elsewhere / "caliper-removing-morph");
    const auto outside = folder_bytes(elsewhere);
    fs::create_directory_symlink(elsewhere, f.ws / "instruments/.staging");
    REQUIRE(f.publish(f.second));
    CHECK(folder_bytes(elsewhere) == outside);
}
