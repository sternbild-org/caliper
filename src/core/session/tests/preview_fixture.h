// Test fixtures for the preview cases on each host.
#pragma once
// Tests of stacked previews: three edits that build on each other stacked on
// a preview from the agent origin while the open blueprint, the history and the
// journal stay as they were; the preview read by blueprint.get, preview.diff,
// panel.render and Session::resolve(); a commit from the ui origin as one
// undo step that one undo reverts and the journal replays; a commit refused
// to every agent origin; a discard that leaves no trace; a stack that
// survives a change of the open blueprint and one that conflicts; expiry and the
// bounds; the scope of a preview of one panel; and the X-Caliper-Preview
// header of the stand-in's server.
#include "support/builder/format_checks.h"
#include <core/session/command_server.h>
#include <core/session/frame_snapshot.h>
#include <core/session/session.h>

#include <core/commands/journal.h>
#include <core/blueprint/format.h>

#include <doctest/doctest.h>

#include <chrono>

#include "core/session/tests/helpers.h"

using namespace caliper_builder;
using namespace session_test;
using nlohmann::json;

namespace {

const CommandOrigin kUi = CommandOrigin::ui;
const CommandOrigin kAgent = CommandOrigin::agent;

// A clock the tests move by hand.
struct Clock {
    std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
};

CommandResult in_preview(Session& s, const std::string& preview, const std::string& name, json args,
                         CommandOrigin origin = kAgent) {
    CommandInvocation inv;
    inv.name = name;
    inv.args = std::move(args);
    inv.origin = origin;
    inv.preview = preview;
    return s.invoke(std::move(inv));
}

json ok_in(Session& s, const std::string& preview, const std::string& name, json args, CommandOrigin origin = kAgent) {
    const CommandResult r = in_preview(s, preview, name, std::move(args), origin);
    INFO(name << ": " << r.error.code << " at " << r.error.where << ": " << r.error.message);
    REQUIRE(r.ok);
    return r.result();
}

std::string err_in(Session& s, const std::string& preview, const std::string& name, json args,
                   CommandOrigin origin = kAgent) {
    const CommandResult r = in_preview(s, preview, name, std::move(args), origin);
    INFO(name << " answered " << (r.ok ? r.result().dump() : r.error.message));
    CHECK_FALSE(r.ok);
    return r.error.code;
}

// A workspace with a metrics table and a 2 by 3 tensor, and an open blueprint of
// one series panel over the table.
struct Fixture {
    std::string ws;
    std::shared_ptr<Clock> clock = std::make_shared<Clock>();
    std::unique_ptr<Session> s;

    explicit Fixture(const std::string& name, PreviewLimits limits = {}, HistoryLimits history = {}) {
        ws = fresh_dir(name) + "/workspace";
        write_text(ws + "/data/metrics.csv", "step,loss\n0,1.0\n1,0.5\n2,0.25\n");
        write_safetensors_f32(ws + "/data/heat.safetensors", "w", {2, 3}, {1, 2, 3, 4, 5, 6});
        SessionOptions options;
        options.registry.check_results = true;
        options.preview = limits;
        options.registry.history = history;
        auto c = clock;
        options.preview.now = [c] { return c->now; };
        auto opened = Session::open(caliper_test::format_checks, ws, options);
        REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
        s = std::move(opened.session);
        ok(*s, "data.import", {{"paths", {"data/metrics.csv", "data/heat.safetensors"}}});
        ok(*s, "blueprint.new", {{"title", "Dashboard"}});
        ok(*s, "source.add", {{"id", "m"}, {"catalog", "table:metrics"}});
        ok(*s, "panel.create", {{"id", "loss"}, {"primitive", "series"}, {"bind", {{"x", "m.step"}, {"y", "m.loss"}}}});
    }

    std::size_t journal_lines() const { return read_journal(ws + "/journal/commands.jsonl").events.size(); }
    std::size_t steps() const { return s->registry().history_state().undo.size(); }
    std::string text() const { return s->open_blueprint()->text; }

    // Three edits that build on each other: a tensor source, a derived source
    // and a heatmap of it placed beside the loss panel.
    void stack_three(const std::string& preview) {
        ok_in(*s, preview, "source.add", {{"id", "h"}, {"catalog", "tensor:heat_w"}});
        ok_in(*s, preview, "source.add",
              {{"id", "hn"}, {"from", "h"}, {"transform", {{{"op", "normalise"}, {"mode", "minmax"}}}}});
        ok_in(*s, preview, "panel.create", {{"id", "heat"}, {"primitive", "heatmap"}, {"bind", {{"values", "hn"}}}});
    }
};

}  // namespace
