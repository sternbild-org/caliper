#include "core/session/tests/session_fixture.h"
TEST_CASE("blueprint.open refuses a link outside the workspace") {
    Fixture f("blueprint-link");
    fs::create_symlink(f.outside, f.ws + "/link");
    write_text(f.outside + "/evil.blueprint.toml", "caliper_blueprint = 4\n");
    CHECK(err(*f.s, "blueprint.open", {{"path", "link/evil.blueprint.toml"}}) == "blueprint.path_refused");
}
TEST_CASE("saved instrument operations refuse a linked folder or manifest") {
    Fixture f("instrument-links");
    ok(*f.s, "blueprint.new", {{"title", "Local"}});
    ok(*f.s, "instrument.save", {{"id", "local"}});
    const fs::path folder = fs::path(f.ws) / "instruments/local";
    const fs::path external = fs::path(f.outside) / "original.toml";
    const auto text = read_text((folder / "local.caliper.toml").string());
    write_text(external.string(), text);
    fs::remove(folder / "local.caliper.toml");
    fs::create_symlink(external, folder / "local.caliper.toml");
    CHECK(err(*f.s, "instrument.save", {{"id", "local"}, {"overwrite", true}}) == "instrument.write_failed");
    CHECK(err(*f.s, "instrument.save", {{"id", "another"}}) == "instrument.write_failed");
    fs::remove(folder / "local.caliper.toml");
    fs::create_directory_symlink(f.outside, folder.parent_path() / "linked");
    CHECK(err(*f.s, "instrument.save", {{"id", "another"}}) == "instrument.write_failed");
    fs::remove(folder.parent_path() / "linked");
    write_text((folder / "local.caliper.toml").string(), text);
    fs::remove(folder.parent_path() / ".staging");  // The initial save used this empty staging folder.
    fs::create_directory_symlink(f.outside, folder.parent_path() / ".staging");
    CHECK(err(*f.s, "instrument.copy", {{"from", "local"}, {"id", "another"}}) == "instrument.write_failed");
    CHECK_FALSE(fs::exists(folder.parent_path() / "another"));
    CHECK(read_text(external.string()) == text);
}
