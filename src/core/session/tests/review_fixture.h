// Test fixtures for the review cases on each host.
#pragma once
// Tests of the review of blueprint edits in the command layer: for each origin
// through the session and its registry, an edit that changes the open blueprint is
// parked with its diff and the validator's warnings, then approved or denied,
// while a dry run, an edit of a preview, an edit that changes nothing and one
// that fails run at once; an approval after the open blueprint changed applies only
// the change that was shown; the queue and the stand-in's server hold a
// reviewed call until it is approved, denied or timed out; and the stand-in
// host reviews the origins its --review option names and prints each pending
// approval with its diff. The journal and the history are checked after each
// outcome.
#include "support/builder/format_checks.h"
#include <core/platform/subprocess.h>
#include <core/session/command_server.h>
#include <core/session/session.h>

#include <core/commands/journal.h>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <map>
#include <thread>

#include "core/session/tests/helpers.h"
#include "support/test_wait.h"

using namespace caliper_builder;
using namespace session_test;
using nlohmann::json;

namespace {

const CommandOrigin kUi = CommandOrigin::ui;
const CommandOrigin kAgent = CommandOrigin::agent;
const CommandOrigin kMcp = CommandOrigin::mcp;
const CommandOrigin kApi = CommandOrigin::api;

// A workspace with a metrics table and an open blueprint of one series panel.
struct Fixture {
    std::string ws;
    std::unique_ptr<Session> s;

    explicit Fixture(const std::string& name) {
        ws = fresh_dir(name) + "/workspace";
        write_text(ws + "/data/metrics.csv", "step,loss\n0,1.0\n1,0.5\n2,0.25\n");
        s = open_session(ws);
        ok(*s, "data.import", {{"paths", {"data/metrics.csv"}}});
        ok(*s, "blueprint.new");
        ok(*s, "source.add", {{"id", "m"}, {"catalog", "table:metrics"}});
        ok(*s, "panel.create", {{"id", "loss"}, {"primitive", "series"}, {"bind", {{"x", "m.step"}, {"y", "m.loss"}}}});
    }

    JournalRead journal() const { return read_journal(ws + "/journal/commands.jsonl"); }
    std::size_t lines() const { return journal().events.size(); }
    std::size_t steps() const { return s->registry().history_state().undo.size(); }
    std::string text() const { return s->open_blueprint()->text; }
    std::optional<std::string> title() const { return s->open_blueprint()->blueprint.find_panel("loss")->title; }

    json title_patch(const std::string& title) const { return {{"id", "loss"}, {"patch", {{"title", title}}}}; }
};


}  // namespace
