// A second process holds a file lock of Caliper while this thread, which drains the queue, needs the lock.
// Each case ends the call and one more command before that process releases the lock. A call that waits for
// the lock never returns here, and the long-test notice names its case.
#include "../piece_fixture.h"
#include "../../support/platform/test_proc_posix.h"

#include <core/commands/permissions.h>
#include <runtime/instrument_host/instrument_loader.h>
#include <runtime/instrument_host/negotiation.h>

namespace {

// The process has the lock from the end of the constructor to release().
struct LockHolder {
    Proc process;

    LockHolder(const char* lock, const std::string& path) {
        REQUIRE(process.start(CALIPER_LOCK_HOLDER_EXE, {lock, path}, {}));
        REQUIRE(process.read_until("held\n"));
    }
    void release() {
        CHECK(process.stop());  // It still ran, thus it held the lock until now.
        process.wait();
    }
};

}  // namespace

TEST_CASE("held lock: history.undo of instrument files waits on a worker, and the next command ends first") {
    const std::string ws = fresh_dir("held-lock-undo") + "/workspace";
    auto s = open_session(ws);
    ok(*s, "blueprint.new");
    ok(*s, "instrument.save", {{"id", "draft"}});
    ok(*s, "instrument.copy", {{"from", "draft"}, {"id", "copy"}});
    LockHolder holder("workspace", ws);
    CommandInvocation undo;
    undo.name = "history.undo";
    undo.origin = CommandOrigin::ui;
    const auto receipt = s->invoke(std::move(undo));
    REQUIRE_MESSAGE(receipt.ok, receipt.error.message);
    const json events = ok(*s, "events.wait", {{"job", receipt.result().at("job")}, {"snapshot", true}}).at("events");
    REQUIRE_FALSE(events.empty());
    CHECK_FALSE(events.back().contains("result"));
    CHECK_FALSE(events.back().contains("code"));
    CHECK(fs::exists(ws + "/instruments/copy"));
    holder.release();
    CHECK(s->follow_job(receipt).ok);
    CHECK_FALSE(fs::exists(ws + "/instruments/copy"));
}

TEST_CASE("held lock: a command that writes a piece refuses and succeeds after the release") {
    std::string ws, command;
    auto s = piece_session("held-lock-piece", &ws);
    json args;
    SUBCASE("piece.update") {
        command = "piece.update";
        args = {{"piece", uv_field()}};
    }
    SUBCASE("piece.copy") {
        ok(*s, "piece.update", {{"piece", uv_field()}});
        command = "piece.copy";
        args = {{"from", "workspace"}, {"name", "uv_field"}, {"as", "fork"}};
    }
    SUBCASE("piece.save") {
        ok(*s, "program.create", {{"id", "field"}, {"inline", uv_field("inline_field")}, {"panel", "world"}});
        command = "piece.save";
        args = {{"name", "inline_field"}};
    }
    LockHolder holder("workspace", ws);
    CHECK(err(*s, command, args) == "command.busy");
    ok(*s, "piece.list", {{"from", "workspace"}});
    holder.release();
    ok(*s, command, args);
}

TEST_CASE("held lock: a save of the permissions refuses, leaves the file and succeeds after the release") {
    const std::string root = fresh_dir("held-lock-permissions");
    SessionOptions options;
    options.permissions_file = root + "/app-data/agent-permissions.json";
    const auto s = open_session(root + "/workspace", options);
    REQUIRE(s->set_agent_mode(AgentPrincipal::chat, AgentMode::read_only).ok());
    const std::string saved = read_text(options.permissions_file);
    LockHolder holder("permissions", options.permissions_file);
    CHECK(s->set_agent_mode(AgentPrincipal::chat, AgentMode::ask).code == "command.busy");
    CHECK(read_text(options.permissions_file) == saved);
    ok(*s, "history.list");
    holder.release();
    CHECK(s->set_agent_mode(AgentPrincipal::chat, AgentMode::ask).ok());
    CHECK(read_text(options.permissions_file) != saved);
}

TEST_CASE("held lock: a scan lists the instruments of the workspace") {
    const std::string root = fresh_dir("held-lock-scan"), ws = root + "/workspace";
    auto s = open_session(ws);
    ok(*s, "blueprint.new");
    ok(*s, "instrument.save", {{"id", "draft"}});
    REQUIRE(fs::exists(ws + "/instruments/.staging"));
    LockHolder holder("workspace", ws);
    caliper_host::InstrumentLoader loader(caliper_host::host_caps(), root + "/data");
    loader.set_workspace(ws);
    CHECK(loader.scan(caliper_host::workspace_instruments_dir(ws)) == 1);
    CHECK(loader.rescan_workspace() == 1);
    holder.release();
}

TEST_CASE("held lock: a scan reads the data schema stamp, and a raise to a recorded schema returns") {
    const std::string root = fresh_dir("held-lock-stamp"), folder = root + "/instruments", data = root + "/data/x.old";
    write_text(folder + "/old.caliper.toml", "[instrument]\nid=\"x.old\"\nname=\"Old\"\nversion=\"1.0.0\"\n"
                                             "[compat]\nabi_epoch=4\n[data]\nschema=2\n");
    write_text(folder + "/" + caliper_host::instrument_library_name("old"), "never opened");
    REQUIRE(caliper_host::raise_data_schema_stamp(data, 3));
    LockHolder holder("stamp", data);
    caliper_host::InstrumentLoader loader(caliper_host::host_caps(), root + "/data");
    REQUIRE(loader.scan(folder) == 1);
    CHECK(loader.at(0).status_text == "Stored data is schema 3; this instrument reads schema 2.");
    CHECK(caliper_host::raise_data_schema_stamp(data, 3));
    holder.release();
}
