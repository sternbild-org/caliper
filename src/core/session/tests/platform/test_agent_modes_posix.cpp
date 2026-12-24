#include "core/session/tests/session_files.h"
#include "core/session/tests/agent_modes_fixture.h"
TEST_CASE("links to a protected file cannot replace it through a command") {
    // The hardest case: the workspace is the settings folder itself.
    const std::string root = fresh_dir("modes-protected-links");
    const std::string settings = root + "/app-data";
    const std::string perms = settings + "/agent-permissions.json";
    const std::string chat_file = settings + "/side-chat.json";
    write_text(settings + "/data/metrics.csv", "step,loss\n0,1.0\n1,0.5\n");
    write_text(chat_file, "{\"agent\": \"editor\"}");
    SessionOptions o;
    o.permissions_file = perms;
    o.protected_files = {chat_file};
    auto opened = Session::open(caliper_test::format_checks, settings, o);
    REQUIRE(opened.error.ok());
    Session& s = *opened.session;
    REQUIRE(s.set_agent_mode(AgentPrincipal::chat, AgentMode::allow_all).ok());
    const std::string perms_text = read_text(perms);
    const std::string chat_text = read_text(chat_file);
    auto unchanged = [&] {
        CHECK(read_text(perms) == perms_text);
        CHECK(read_text(chat_file) == chat_text);
    };
    ok(s, "data.import", {{"paths", {"data/metrics.csv"}}});
    ok(s, "blueprint.new");
    // A link from an instrument's blueprint file to each protected file, by its name
    // and by a case variant: the save is refused even after the person
    // approved the overwrite.
    auto approve_save = [&](const std::string& id) {
        const CommandResult r = chat(s, "instrument.save", {{"id", id}, {"overwrite", true}});
        if (r.error.code != "command.needs_approval") return r;
        return s.follow_job(s.registry().approve(r.approval));
    };
    const std::vector<std::pair<std::string, std::string>> links = {
        {"linked", perms}, {"chatlink", chat_file}, {"casevariant", settings + "/AGENT-PERMISSIONS.JSON"}};
    for (const auto& link : links) {
        INFO(link.first);
        fs::create_directories(settings + "/instruments/" + link.first);
        fs::create_symlink(link.second, settings + "/instruments/" + link.first + "/" + link.first + ".blueprint.toml");
        const CommandResult r = approve_save(link.first);
        CHECK(r.error.code == "instrument.write_failed");
        CHECK(r.error.message.find("protected") != std::string::npos);
        CHECK(fs::is_symlink(settings + "/instruments/" + link.first + "/" + link.first + ".blueprint.toml"));
        unchanged();
    }
    // A hard link to the permissions file under an instrument's name.
    fs::create_directories(settings + "/instruments/hard");
    fs::create_hard_link(perms, settings + "/instruments/hard/hard.blueprint.toml");
    CHECK(approve_save("hard").error.code == "instrument.write_failed");
    unchanged();
    // A loader file that is a link to the permissions file.
    fs::create_directories(settings + "/loaders");
    fs::create_symlink(perms, settings + "/loaders/linked.loader.toml");
    const CommandResult made = chat(s, "loader.create", {{"text", "caliper_loader = 0\n[loader]\nid = \"linked\"\n[input]\n"
                                                                  "path = \"data/metrics.csv\"\n[[output]]\nname = \"l\"\n"}});
    CHECK(made.error.code == "loader.protected_file");
    unchanged();
    // A folder of loader outputs that leads to the folder above the settings
    // folder: deleting the loader app-data, whose outputs folder would be the
    // settings folder, leaves it in place.
    write_text(settings + "/data/app-data.csv", "step,acc\n0,0.5\n");
    const json imported = ok(s, "data.import", {{"paths", {"data/app-data.csv"}}});
    REQUIRE(imported["loaders"][0]["id"] == "app-data");
    fs::remove_all(settings + "/loader-outputs");
    fs::create_directory_symlink(root, settings + "/loader-outputs");
    CHECK(chat(s, "loader.delete", {{"id", "app-data"}}).ok);
    CHECK(fs::exists(perms));
    CHECK(fs::exists(settings + "/data/metrics.csv"));
    unchanged();
}
TEST_CASE("a journal or a workspace database that leads to the permissions file stops the workspace from opening") {
    int n = 0;
    for (const char* which : {"journal link", "journal hard link", "database link"}) {
        INFO(which);
        const std::string root = fresh_dir("modes-open-links-" + std::to_string(n++));
        const std::string perms = root + "/app-data/agent-permissions.json";
        const std::string ws = root + "/workspace";
        AgentPermissionsFile file;
        file.chat = AgentMode::read_only;
        REQUIRE(write_agent_permissions(perms, file).ok());
        const std::string before = read_text(perms);
        fs::create_directories(ws + "/journal");
        const std::string target = std::string(which).rfind("database", 0) == 0 ? ws + "/workspace.duckdb"
                                                                                 : ws + "/journal/commands.jsonl";
        if (std::string(which) == "journal hard link") fs::create_hard_link(perms, target);
        else fs::create_symlink(perms, target);
        SessionOptions o;
        o.permissions_file = perms;
        auto opened = Session::open(caliper_test::format_checks, ws, o);
        // Without the check, the journal would append its lines to the file
        // and the database would take it over; either would change it.
        CHECK_FALSE(opened.error.ok());
        CHECK(opened.error.code.find("protected_file") != std::string::npos);
        CHECK(read_text(perms) == before);
    }
}

TEST_CASE("a mode change withdraws and restores the saved permission") {
    Fixture f("modes-hand-permissions");
    write_text(f.perms, R"({"version": 1, "rules": [{"agent": "editor", "command": "panel.patch"}]})");
    restrict_permissions(f.perms);
    // The next command of the chat's agent reads the file and runs without a card.
    REQUIRE(chat(*f.s, "panel.patch", retitle("By hand")).ok);
    CHECK(f.last_event().allowed_by == "saved_rule");
    CHECK(f.s->saved_agent_rules() == std::vector<AgentRule>{{"editor", "panel.patch"}});
    // The app's frame hears of the reload once.
    CHECK(f.s->refresh_permissions());
    CHECK_FALSE(f.s->refresh_permissions());
    // A chmod alone is a change: write access for the group grants nothing,
    // and its end grants the rule again.
    fs::permissions(f.perms, fs::perms::group_write, fs::perm_options::add);
    CHECK(f.s->refresh_permissions());
    CHECK(f.s->saved_agent_rules().empty());
    CHECK(f.s->permission_errors().count == 1);
    fs::permissions(f.perms, fs::perms::group_write, fs::perm_options::remove);
    CHECK(f.s->refresh_permissions());
    CHECK(f.s->saved_agent_rules() == std::vector<AgentRule>{{"editor", "panel.patch"}});
}
