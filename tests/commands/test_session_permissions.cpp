// Tests of the permission file, permission notices and window actions.
#include "app/builder/app_session.h"
#include "core/commands/command.h"
#include "core/commands/journal.h"
#include "core/commands/permissions.h"
#include "core/commands/queue.h"
#include "core/events_gen.h"
#include "core/session/events.h"
#include "core/session/frame_snapshot.h"
#include "core/session/session.h"
#include "runtime/interface_engine/luau_checks.h"
#include "support/test_temp.h"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <future>
#include <ios>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace cb = caliper_builder;
namespace fs = std::filesystem;

TEST_CASE("app session: the status bar and the settings say when the file still holds Allow all") {
    const fs::path root = caliper_test::unique_temp_path("caliper-app-session-allow-all");
    fs::create_directories(root / "app-data");
    cb::SessionOptions o;
    o.permissions_file = (root / "app-data" / "agent-permissions.json").string();
    cb::Session::Open opened = cb::Session::open(caliper_ui::luau_checks(), (root / "ws").string(), o);
    REQUIRE(opened.error.ok());
    cb::Session& s = *opened.session;
    CHECK(caliper_host::allow_all_status(*s.publish_frame()->permissions).empty());
    CHECK(caliper_host::permission_save_note(*s.publish_frame()->permissions).empty());
    REQUIRE(s.set_agent_mode(cb::AgentPrincipal::chat, cb::AgentMode::allow_all).ok());
    CHECK(caliper_host::allow_all_status(*s.publish_frame()->permissions) == "allow all for side chat");
    REQUIRE(s.set_agent_mode(cb::AgentPrincipal::mcp, cb::AgentMode::allow_all).ok());
    CHECK(caliper_host::allow_all_status(*s.publish_frame()->permissions) == "allow all for side chat and MCP clients");
    const auto before = s.publish_frame()->permissions;
    // The person ends the chat's Allow all and the save fails: both places say
    // that the file still holds it.
    std::error_code ec;
    fs::remove(o.permissions_file + ".lock", ec);
    fs::create_directories(o.permissions_file + ".lock/keep");
    CHECK_FALSE(s.set_agent_mode(cb::AgentPrincipal::chat, cb::AgentMode::ask).ok());
    CHECK(caliper_host::allow_all_status(*s.publish_frame()->permissions) == "allow all for MCP clients  \xc2\xb7  allow all in the saved file for side chat");
    CHECK(before->active.chat == cb::AgentMode::allow_all);
    CHECK(s.publish_frame()->permissions->active.chat == cb::AgentMode::ask);
    const std::string note = caliper_host::permission_save_note(*s.publish_frame()->permissions);
    CHECK(note.find("could not be saved") != std::string::npos);
    CHECK(note.find("The file still says Allow all for Side chat, which returns at the next launch.") != std::string::npos);
    CHECK(note.find("Choose the mode again to save it.") != std::string::npos);
    // Choosing the mode again once the save works clears both.
    fs::remove_all(o.permissions_file + ".lock", ec);
    REQUIRE(s.set_agent_mode(cb::AgentPrincipal::chat, cb::AgentMode::ask).ok());
    CHECK(caliper_host::allow_all_status(*s.publish_frame()->permissions) == "allow all for MCP clients");
    CHECK(caliper_host::permission_save_note(*s.publish_frame()->permissions).empty());
    // The person edits the file and leaves errors: the note names their count
    // and the first, and the file grants nothing, Allow all included.
    std::ofstream(o.permissions_file, std::ios::binary | std::ios::trunc)
        << R"({"version": 1, "extra": 1, "modes": {"mcp": "allow_all"},
              "rules": [{"agent": "claude", "command": "blueprint.open"}]})";
    fs::permissions(o.permissions_file, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
    CHECK(s.refresh_permissions());
    const std::string errors = caliper_host::permission_save_note(*s.publish_frame()->permissions);
    CHECK(errors.rfind("The agent permissions file has 2 errors, so it grants nothing until you fix them. "
                       "First error: Ignored the unknown field extra.",
                       0) == 0);
    CHECK(caliper_host::allow_all_status(*s.publish_frame()->permissions).empty());
    // A mode chosen while the file has errors is not saved. Once the person
    // fixes the file to another mode, the note still names the file's mode.
    CHECK(s.set_agent_mode(cb::AgentPrincipal::chat, cb::AgentMode::read_only).code == "permissions.read_failed");
    std::ofstream(o.permissions_file, std::ios::binary | std::ios::trunc)
        << R"({"version": 1, "modes": {"chat": "accept_edits"}})";
    CHECK(s.refresh_permissions());
    const std::string kept = caliper_host::permission_save_note(*s.publish_frame()->permissions);
    CHECK(kept.find("could not be saved") == std::string::npos);
    CHECK(kept.find("The file still says Accept edits for Side chat, which returns at the next launch.") !=
          std::string::npos);
    CHECK(kept.find("Choose the mode again to save it.") != std::string::npos);
    s.close();
    opened.session.reset();
    fs::remove_all(root, ec);
}

TEST_CASE("app session: a permission action tells other clients only of a change, and the journal has its result") {
    using Action = cb::Session::WindowAction;
    const fs::path root = caliper_test::unique_temp_path("caliper-app-session-permission-result");
    fs::create_directories(root / "app-data");
    cb::SessionOptions o;
    o.permissions_file = (root / "app-data" / "agent-permissions.json").string();
    cb::Session::Open opened = cb::Session::open(caliper_ui::luau_checks(), (root / "ws").string(), o);
    REQUIRE(opened.error.ok());
    cb::Session& s = *opened.session;
    const auto cursor = s.events().latest();
    auto applied = [&](std::future<cb::CommandResult> action) {
        s.queue().drain();
        return action.get().error.code;
    };
    auto write_by_hand = [&](const std::string& text) {
        std::ofstream(o.permissions_file, std::ios::binary | std::ios::trunc) << text;
        fs::permissions(o.permissions_file, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
    };
    // The person dismisses the notice while the action of its button waits.
    write_by_hand(R"({"version": 1, "rules": [{"agent": "claude", "command": "panel.patch"}]})");
    REQUIRE(s.refresh_permissions());
    auto revoke = s.submit_window_action(Action::remove_rule, [&] {
        return caliper_host::permission_notice_act(s, 0, "Always allow panel.patch for claude");
    });
    s.dismiss_permission_change();
    CHECK(applied(std::move(revoke)) == "permissions.changed");
    CHECK(s.saved_agent_rules() == std::vector<cb::AgentRule>{{"claude", "panel.patch"}});
    CHECK(applied(s.submit_window_action(Action::remove_rule, [&] {
        return s.revoke_agent_rule({"claude", "panel.create"});
    })) == "permissions.changed");
    CHECK(s.events().read(cursor, {{cb::EventKind::window}, {}}, 1).events.empty());
    // A restriction holds at once, also when the file does not take it.
    write_by_hand("{");
    CHECK(applied(s.submit_window_action(Action::set_mode, [&] {
        return s.set_agent_mode(cb::AgentPrincipal::chat, cb::AgentMode::read_only);
    })) == "permissions.read_failed");
    CHECK(s.agent_mode(cb::AgentPrincipal::chat) == cb::AgentMode::read_only);
    CHECK(s.events().read(cursor, {{cb::EventKind::window}, {}}, 2).events.size() == 1);

    const auto journal = cb::read_journal(s.workspace() + "/journal/commands.jsonl");
    std::vector<std::pair<std::string, std::string>> results;
    for (const auto& entry : journal.events)
        if (entry.name.rfind("window.", 0) == 0) results.emplace_back(entry.name, entry.error);
    CHECK(results == std::vector<std::pair<std::string, std::string>>{{"window.remove_rule", "permissions.changed"},
                                                                      {"window.remove_rule", "permissions.changed"},
                                                                      {"window.set_mode", "permissions.read_failed"}});
    s.close();
    opened.session.reset();
    fs::remove_all(root);
}

TEST_CASE("app session: the notice names what another writer changed in agent-permissions.json, and its buttons act") {
    using Notice = std::vector<std::pair<std::string, std::string>>;
    const fs::path root = caliper_test::unique_temp_path("caliper-app-session-notice");
    fs::create_directories(root / "app-data");
    cb::SessionOptions o;
    o.permissions_file = (root / "app-data" / "agent-permissions.json").string();
    auto write_by_hand = [&](const std::string& text) {
        std::ofstream(o.permissions_file, std::ios::binary | std::ios::trunc) << text;
        fs::permissions(o.permissions_file, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
    };
    auto file_rules = [&] { return cb::read_agent_permissions(o.permissions_file).file.rules; };
    cb::Session::Open opened = cb::Session::open(caliper_ui::luau_checks(), (root / "ws").string(), o);
    REQUIRE(opened.error.ok());
    cb::Session& s = *opened.session;
    // The app's own save shows no notice.
    REQUIRE(s.set_agent_mode(cb::AgentPrincipal::chat, cb::AgentMode::accept_edits).ok());
    CHECK_FALSE(s.refresh_permissions());
    CHECK(caliper_host::permission_notice(*s.publish_frame()->permissions).empty());
    // A rule that another writer adds shows with Revoke, which removes it from the file.
    write_by_hand(R"({"version": 1, "modes": {"chat": "accept_edits"},
                      "rules": [{"agent": "opencode", "command": "panel.patch"}]})");
    CHECK(s.refresh_permissions());
    CHECK(caliper_host::permission_notice(*s.publish_frame()->permissions) == Notice{{"Always allow panel.patch for opencode", "Revoke"}});
    // A button acts only on the line that it showed.
    CHECK(caliper_host::permission_notice_act(s, 0, "Always allow panel.create for opencode").code == "permissions.changed");
    CHECK(caliper_host::permission_notice_act(s, 0, "Always allow panel.patch for opencode").ok());
    CHECK(file_rules().empty());
    CHECK(caliper_host::permission_notice(*s.publish_frame()->permissions).empty());
    CHECK_FALSE(s.refresh_permissions());
    // A switch to Allow all from outside shows with End, which sets Ask.
    write_by_hand(R"({"version": 1, "modes": {"chat": "allow_all", "mcp": "read_only"}})");
    CHECK(s.refresh_permissions());
    CHECK(caliper_host::permission_notice(*s.publish_frame()->permissions) ==
          Notice{{"Side chat: Allow all, was Accept edits", "End"}, {"MCP clients: Read only, was Ask", ""}});
    CHECK(caliper_host::permission_notice_act(s, 1, "MCP clients: Read only, was Ask").code == "permissions.changed");
    CHECK(caliper_host::permission_notice_act(s, 0, "Side chat: Allow all, was Accept edits").ok());
    CHECK(cb::read_agent_permissions(o.permissions_file).file.chat == cb::AgentMode::ask);
    CHECK(caliper_host::permission_notice(*s.publish_frame()->permissions) == Notice{{"MCP clients: Read only, was Ask", ""}});
    // Dismiss makes the file as read what the person knows; a removal then shows with no button.
    s.dismiss_permission_change();
    CHECK(caliper_host::permission_notice(*s.publish_frame()->permissions).empty());
    write_by_hand(R"({"version": 1, "modes": {"mcp": "read_only"},
                      "rules": [{"agent": "mcp", "command": "panel.patch"}]})");
    CHECK(s.refresh_permissions());
    s.dismiss_permission_change();
    write_by_hand(R"({"version": 1, "modes": {"mcp": "read_only"}})");
    CHECK(s.refresh_permissions());
    CHECK(caliper_host::permission_notice(*s.publish_frame()->permissions) == Notice{{"Removed: Always allow panel.patch for MCP clients", ""}});
    s.dismiss_permission_change();
    // An edit that the app's own save reads before any reload stays another
    // writer's change, and the person's own choice in that save shows none.
    write_by_hand(R"({"version": 1, "modes": {"mcp": "read_only"},
                      "rules": [{"agent": "claude", "command": "panel.patch"}]})");
    REQUIRE(s.set_agent_mode(cb::AgentPrincipal::mcp, cb::AgentMode::ask).ok());
    CHECK(caliper_host::permission_notice(*s.publish_frame()->permissions) == Notice{{"Always allow panel.patch for claude", "Revoke"}});
    s.dismiss_permission_change();
    // A rule for a command that can start code is no error of the file,
    // so the other rules apply, but it never applies: the notice and the
    // Settings note say so, and Revoke removes it.
    write_by_hand(R"({"version": 1, "rules": [{"agent": "claude", "command": "panel.patch"},
                                             {"agent": "claude", "command": "loader.run"}]})");
    CHECK(s.refresh_permissions());
    CHECK(s.permission_errors().count == 0);
    const std::string code_line =
        "Rule error: Always allow loader.run for claude never applies, because it can run Python";
    CHECK(caliper_host::permission_notice(*s.publish_frame()->permissions) == Notice{{code_line, "Revoke"}});
    CHECK(caliper_host::permission_save_note(*s.publish_frame()->permissions) ==
          "A rule of the agent permissions file has an error: Always allow loader.run for claude never applies, "
          "because no rule lets a Python loader, a run start or an instrument library run without a card. The other "
          "rules apply.");
    CHECK(caliper_host::permission_notice_act(s, 0, code_line).ok());
    CHECK(file_rules() == std::vector<cb::AgentRule>{{"claude", "panel.patch"}});
    CHECK(caliper_host::permission_save_note(*s.publish_frame()->permissions).empty());
    write_by_hand(R"({"version": 1, "rules": [{"agent": "claude", "command": "panel.patch"},
                                             {"agent": "mcp", "command": "app.launch"}]})");
    CHECK(s.refresh_permissions());
    const std::string launch_line =
        "Rule error: Always allow app.launch for MCP clients never applies, because it can start native code";
    CHECK(caliper_host::permission_notice(*s.publish_frame()->permissions) == Notice{{launch_line, "Revoke"}});
    CHECK(caliper_host::permission_notice_act(s, 0, launch_line).ok());
    write_by_hand(R"({"version": 1, "modes": {"mcp": "allow_all"},
                      "rules": [{"agent": "opencode", "command": "panel.patch"}]})");
    CHECK(s.refresh_permissions());
    CHECK(caliper_host::permission_notice(*s.publish_frame()->permissions) == Notice{{"MCP clients: Allow all, was Ask", "End"},
                                                       {"Always allow panel.patch for opencode", "Revoke"},
                                                       {"Removed: Always allow panel.patch for claude", ""}});
    // A change that the writer undoes before the person acts still shows,
    // with no End once the file no longer holds Allow all.
    write_by_hand(R"({"version": 1, "rules": [{"agent": "opencode", "command": "panel.patch"}]})");
    CHECK(s.refresh_permissions());
    const Notice before = caliper_host::permission_notice(*s.publish_frame()->permissions);
    CHECK(before == Notice{{"MCP clients: Allow all, was Ask", ""},
                           {"MCP clients: Ask, was Allow all", ""},
                           {"Always allow panel.patch for opencode", "Revoke"},
                           {"Removed: Always allow panel.patch for claude", ""}});
    CHECK(caliper_host::permission_notice_act(s, 0, "MCP clients: Allow all, was Ask").code == "permissions.changed");
    // A file with errors grants nothing and leaves the lines as they were,
    // with no Revoke while there is nothing to revoke.
    write_by_hand(R"({"version": 1, "extra": 1})");
    CHECK(s.refresh_permissions());
    CHECK(s.saved_agent_rules().empty());
    CHECK(caliper_host::permission_notice(*s.publish_frame()->permissions) == Notice{{"MCP clients: Allow all, was Ask", ""},
                                                       {"MCP clients: Ask, was Allow all", ""},
                                                       {"Always allow panel.patch for opencode", ""},
                                                       {"Removed: Always allow panel.patch for claude", ""}});
    // Fixed again, the lines come back with Revoke.
    write_by_hand(R"({"version": 1, "rules": [{"agent": "opencode", "command": "panel.patch"}]})");
    CHECK(s.refresh_permissions());
    CHECK(caliper_host::permission_notice(*s.publish_frame()->permissions) == before);
    s.close();
    opened.session.reset();
    std::error_code ec;
    fs::remove_all(root, ec);
}
