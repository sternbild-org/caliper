// Test fixtures for the agent modes cases on each host.
#pragma once
// Tests of agent permissions in the session (permissions.h, design/
// command-layer.md, Agent permissions): each mode of the side chat's agent,
// the widget agent left as it was, rules for this session and saved ones that
// survive a restart and are revoked, the lines no mode or rule crosses, a mode
// changed while an approval waits, and that no command sets a mode or a rule.
#include "support/builder/format_checks.h"
#include <core/session/blueprint_edit.h>
#include <core/session/session.h>

#include <core/commands/journal.h>

#include <doctest/doctest.h>

#include "core/session/tests/helpers.h"
#include "core/session/session_internal.h"

using namespace caliper_builder;
using namespace session_test;
using nlohmann::json;

namespace {

CommandResult send(Session& s, const std::string& name, json args, CommandOrigin origin, const std::string& client) {
    CommandInvocation inv;
    inv.name = name;
    inv.args = std::move(args);
    inv.origin = origin;
    inv.client = client;
    return s.follow_job(s.invoke(std::move(inv)));
}

CommandResult chat(Session& s, const std::string& name, json args = json::object()) {
    return send(s, name, std::move(args), CommandOrigin::agent, "chat");
}

// A workspace with a loader and an open blueprint of one panel, saved as dash.
struct Fixture {
    std::string ws;
    std::string perms;
    std::unique_ptr<Session> s;

    // `shared_perms` names the permissions file of another fixture, as a
    // second app on the same app-data folder has it.
    explicit Fixture(const std::string& name, const std::string& shared_perms = {}) {
        const std::string root = fresh_dir(name);
        ws = root + "/workspace";
        perms = shared_perms.empty() ? root + "/app-data/agent-permissions.json" : shared_perms;
        write_text(ws + "/data/metrics.csv", "step,loss\n0,1.0\n1,0.5\n");
        reopen();
        ok(*s, "data.import", {{"paths", {"data/metrics.csv"}}});
        ok(*s, "blueprint.new", {{"title", "Dash"}});
        ok(*s, "source.add", {{"id", "m"}, {"catalog", "table:metrics"}});
        ok(*s, "panel.create", {{"id", "loss"}, {"primitive", "series"}, {"bind", {{"x", "m.step"}, {"y", "m.loss"}}}});
        ok(*s, "instrument.save", {{"id", "dash"}});
    }
    void reopen() {
        s.reset();
        SessionOptions o;
        o.registry.check_results = true;
        o.permissions_file = perms;
        auto opened = Session::open(caliper_test::format_checks, ws, o);
        REQUIRE(opened.error.ok());
        s = std::move(opened.session);
        s->set_chat_agent("editor");
    }
    std::string title() const { return s->open_blueprint()->blueprint.panels.at(0).title.value_or(""); }
    std::string loader() { return ok(*s, "loader.list")["loaders"][0]["id"].get<std::string>(); }
    JournalEvent last_event() const {
        const auto read = read_journal(ws + "/journal/commands.jsonl");
        REQUIRE_FALSE(read.events.empty());
        return read.events.back();
    }
};

json retitle(const std::string& title) { return {{"id", "loss"}, {"patch", {{"title", title}}}}; }

}  // namespace
