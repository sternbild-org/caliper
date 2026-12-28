// Approval Card Test Fixtures
#pragma once
#include "app/builder/approval_cards.h"
#include "runtime/blueprint_runtime/approval_strip.h"
#include "runtime/blueprint_runtime/diff_line.h"
#include "runtime/blueprint_runtime/layout_rect.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_workspace.h"
#include "runtime/interface_engine/luau_checks.h"

#include <core/blueprint/format.h>
#include <core/commands/command.h>
#include <core/commands/queue.h>
#include <core/session/session.h>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <future>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace approval_cards_test {

using blueprint_test::fresh_dir;
using blueprint_test::ok;
using blueprint_test::write_parquet;
using caliper_builder::CommandInvocation;
using caliper_builder::CommandOrigin;
using caliper_builder::CommandResult;
using caliper_host::ApprovalCard;
using caliper_host::ApprovalCardLayout;
using caliper_host::ApprovalCardShape;
using caliper_host::ApprovalCards;
using caliper_host::ApprovalLayoutInput;
using caliper_host::ApprovalLayoutMetrics;
using caliper_host::ApprovalStripLayout;
using caliper_host::WidgetDiffLine;
using caliper_host::WidgetFont;
using caliper_host::WidgetMeasure;
using caliper_host::WidgetRect;
using nlohmann::json;
using std::size_t;
using namespace std::chrono_literals;

inline bool ready(std::future<CommandResult>& f) { return f.wait_for(0s) == std::future_status::ready; }

// A workspace with one table and an open blueprint of one series panel, a
// session, and the cards over it.
struct Rig {
    std::string root, ws;
    std::unique_ptr<caliper_builder::Session> s;
    std::vector<std::array<std::string, 3>> activity;
    std::ostringstream err;
    std::unique_ptr<ApprovalCards> cards;
    double now = 0.0;

    explicit Rig(const std::string& name) {
        root = fresh_dir("cards-" + name);
        ws = root + "/ws";
        write_parquet(root + "/data/m.parquet",
                      "SELECT range AS step, 0.1 + 2.0 * exp(-range / 50.0) AS loss, "
                      "0.1 + 0.8 * (1 - exp(-range / 40.0)) AS accuracy FROM range(100)");
        caliper_builder::SessionOptions o;
        o.registry.check_results = true;
        o.permissions_file = root + "/agent-permissions.json";
        auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), ws, o);
        REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
        s = std::move(opened.session);
        ok(*s, "data.import", {{"paths", {root + "/data/m.parquet"}}, {"run", true}});
        ok(*s, "blueprint.new", {{"title", "Board"}});
        ok(*s, "source.add", {{"id", "m"}, {"catalog", "table:m"}});
        ok(*s, "panel.create",
           {{"id", "curves"}, {"primitive", "series"}, {"title", "Loss and accuracy"},
            {"bind", {{"x", "m.step"}, {"y", {"m.loss", "m.accuracy"}}}}, {"options", {{"y_log", true}}}});
        ApprovalCards::Hooks h;
        h.log = [this](const std::string& e, const std::string& o, const std::string& d) {
            activity.push_back({e, o, d});
        };
        h.err = &err;
        cards = std::make_unique<ApprovalCards>(h);
    }
    ~Rig() {
        cards.reset();
        s->close();
    }

    CommandResult outcome(std::future<CommandResult>& response) {
        auto result = response.get();
        REQUIRE(result.error.code == "command.needs_approval");
        while (!result.approval.empty()) {
            const auto answer = s->queue().approval_outcome(result.approval);
            REQUIRE(answer);
            result = *answer;
        }
        return s->follow_job(std::move(result));
    }

    std::future<CommandResult> submit(const std::string& name, json args, CommandOrigin origin = CommandOrigin::mcp,
                                      std::string preview = {}) {
        CommandInvocation inv;
        inv.name = name;
        inv.args = std::move(args);
        inv.origin = origin;
        inv.connection = "client";   // one outside client, which owns each request that it sends
        inv.preview = std::move(preview);
        return s->queue().submit(std::move(inv));
    }
    // One frame of the app: the queue drained, then the cards synced.
    void frame(double dt = 0.2, bool busy = false) {
        now += dt;
        if (!busy) s->queue().drain();
        cards->sync(s.get(), busy, now);
    }
    json open_json() { return caliper_builder::blueprint::to_json(s->open_blueprint()->blueprint); }
    json y_log() {
        const std::optional<caliper_builder::OpenBlueprint> open = s->open_blueprint();
        REQUIRE(open);
        const auto* p = open->blueprint.find_panel("curves");
        REQUIRE(p);
        return caliper_builder::blueprint::to_json(*p)["options"]["y_log"];
    }
    const ApprovalCard& only() {
        REQUIRE(cards->cards().size() == 1);
        return cards->cards().front();
    }
};

inline json y_log_patch(bool on) { return {{"id", "curves"}, {"patch", {{"options", {{"y_log", on}}}}}}; }

inline const WidgetDiffLine* line_for(const ApprovalCard& c, const std::string& key) {
    for (const WidgetDiffLine& l : c.diff)
        if (l.key == key) return &l;
    return nullptr;
}

}  // namespace approval_cards_test
