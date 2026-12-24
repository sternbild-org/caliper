// Tests of each entrance that reads a former name of a command. This program
// compiles the command table with the synthetic names of tests/former_names.
#include <core/commands/command_table.h>
#include <core/commands/journal.h>
#include <core/commands/permissions.h>
#include <core/commands/queue.h>
#include <core/commands/registry.h>

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>

using namespace caliper_builder;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

CommandInvocation inv(const char* name) {
    CommandInvocation i;
    i.name = name;
    i.args = json::object();
    i.origin = CommandOrigin::ui;
    return i;
}

// One file of a test, with this text.
std::string file(const char* name, const std::string& text) {
    fs::create_directories(CALIPER_BUILDER_TEST_TMP);
    const fs::path path = fs::path(CALIPER_BUILDER_TEST_TMP) / name;
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
    fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write);
    return path.string();
}

}  // namespace

TEST_CASE("the table has only the current name of a command") {
    CHECK(current_command_name("frame.capture") == "capture.frame");
    CHECK(current_command_name("capture.frame") == "capture.frame");
    CHECK(find_command_descriptor("capture.frame"));
    CHECK_FALSE(find_command_descriptor("frame.capture"));
}

TEST_CASE("the queue reads a former name before it checks the frame barrier") {
    CommandRegistry registry;
    REQUIRE(registry.add_all(command_table()).ok());
    std::string ran;
    REQUIRE(registry.bind("capture.frame", [&](const CommandContext& c) {
        ran = c.invocation.name;
        return CommandOutput::ok(json::object());
    }).ok());
    CommandQueue queue(registry);
    bool drawn = false;
    queue.bind_to_current_thread([&](CommandOrigin) { return drawn; });
    // A capture has a barrier, thus the thread that draws the frame cannot wait for it.
    CHECK(queue.invoke(inv("frame.capture")).error.code == "capture.unavailable");
    auto reply = queue.submit(inv("frame.capture"));
    REQUIRE(queue.peek().has_value());
    CHECK(queue.peek()->invocation.name == "capture.frame");
    CHECK(queue.drain() == 0);
    drawn = true;
    CHECK(queue.drain() == 1);
    CHECK(reply.get().ok);
    CHECK(ran == "capture.frame");
}

TEST_CASE("a registry without a queue reads a former name") {
    CommandRegistry registry;
    REQUIRE(registry.add_all(command_table()).ok());
    // The refusal names the command that the table has.
    const CommandResult r = registry.invoke(inv("plot.create"));
    CHECK(r.error.code != "command.unknown");
    CHECK(r.error.message.find("plot.create") == std::string::npos);
}

TEST_CASE("a saved rule and a journal event keep their command after a rename") {
    const AgentPermissionsRead rules = read_agent_permissions(
        file("rules.json", R"({"version": 1, "rules": [{"agent": "claude", "command": "plot.create"}]})"));
    CHECK(rules.errors == 0);
    CHECK(rules.file.rules == std::vector<AgentRule>{{"claude", "panel.create"}});
    const JournalRead journal = read_journal(file("commands.jsonl",
        R"({"seq":1,"ts":"t","origin":"ui","name":"plot.create","args":{},"ok":true,"group":null,"event":"do"})" "\n"));
    REQUIRE(journal.events.size() == 1);
    CHECK(journal.events.front().name == "panel.create");
}
