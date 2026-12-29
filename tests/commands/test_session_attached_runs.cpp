// Tests of the commands and run bar for an attached run.
#include "app/builder/app_session.h"
#include "compute/live/live_source.h"
#include "core/commands/approval.h"
#include "core/commands/command.h"
#include "core/commands/command_table.h"
#include "core/commands/journal.h"
#include "core/commands/queue.h"
#include "core/commands/schema.h"
#include "core/events_gen.h"
#include "core/jobs/job_system.h"
#include "core/session/events.h"
#include "core/session/run_control.h"
#include "core/session/session.h"
#include "protocol/net/json.h"
#include "runtime/interface_engine/luau_checks.h"
#include "runtime/live/live_controls.h"
#include "support/app_fixture.h"
#include "support/app_session_fixture.h"
#include "support/app_session_run_link.h"
#include "support/intervention_metadata.h"
#include "support/probe_metadata.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <mutex>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace cb = caliper_builder;
using nlohmann::json;
using caliper_test::TempDir;
using caliper_test::inv;
using caliper_test::write_text;
using caliper_host::AppSession;
using caliper_test::FakeLink;
using caliper_test::FrameLoop;
using caliper_test::call;
using caliper_test::options;

TEST_CASE("app session: Detach from either window ends the current attachment once") {
    TempDir t("detach");
    FakeLink link;
    AppSession app;
    AppSession::Hooks hooks;
    hooks.run_job = [](const auto&, auto work) { work(); return std::string(); };
    hooks.detach = [&](const std::string& attachment) {
        if (!link.is_attached || attachment != link.session) return false;
        link.is_attached = false;
        return true;
    };
    app.set_run_link(&link);
    app.start(options(t.str("ws")), std::move(hooks));
    app.ensure_open();
    app.frame();
    REQUIRE(app.session());
    auto& s = *app.session();
    const auto submit = [&](cb::CommandInvocation request) {
        auto reply = s.queue().submit(std::move(request));
        app.frame();
        return reply.get();
    };
    const auto request = [&](cb::CommandOrigin origin) {
        return inv("app.detach", {{"attachment", link.session}}, origin);
    };
    for (const auto origin : {cb::CommandOrigin::agent, cb::CommandOrigin::mcp, cb::CommandOrigin::viewer,
                              cb::CommandOrigin::api})
        CHECK(submit(request(origin)).error.code == "command.not_allowed");
    auto browser = request(cb::CommandOrigin::ui);
    browser.client = "browser";
    CHECK(submit(browser).error.code == "command.not_allowed");
    browser.connection = "browser-session";
    link.session = "replacement";
    CHECK(submit(browser).error.code == cb::kRunNotAttached);
    REQUIRE(link.is_attached);
    const auto cursor = s.events().latest();
    browser.args["attachment"] = link.session;
    REQUIRE(submit(browser).result() == json{{"detached", true}, {"end", "normal"}});
    CHECK_FALSE(link.is_attached);
    link.is_attached = true;
    app.frame();
    app.request_detach(link.session);
    app.frame();
    CHECK_FALSE(link.is_attached);
    app.frame();
    CHECK(link.sent.empty());
    unsigned ends = 0;
    for (const auto& e : s.events().read(cursor, {{cb::EventKind::run}}, 16).events) {
        if (e.fields.value("attached", true)) continue;
        CHECK(e.origin == "ui");
        CHECK(e.fields.at("end") == "normal");
        ++ends;
    }
    CHECK(ends == 2);
    app.close();
    const auto journal = cb::read_journal(t.str("ws") + "/journal/commands.jsonl");
    REQUIRE(journal.error.ok());
    REQUIRE(journal.events.size() >= 2);
    CHECK(journal.events.back().name == "app.detach");
    CHECK(journal.events.back().ok);
    CHECK(journal.events[journal.events.size() - 2].ok);
    CHECK(journal.events[journal.events.size() - 2].name == "app.detach");
}

TEST_CASE("app session: the session holds the app's run control, and the run commands act through it") {
    TempDir t("run");
    FakeLink link;   // outlives the frame loop, which reads it until it stops
    FrameLoop loop;
    loop.session.set_run_link(&link);   // before the frame thread starts
    loop.run(options(t.str("ws")));
    cb::Session& s = loop.open();
    CHECK(s.run_control() == loop.session.run_control());

    cb::CommandResult r = call(s, inv("run.state"));
    REQUIRE(r.ok);
    CHECK(r.result()["script"] == "train.py");
    CHECK(r.result()["params"].size() == 3);
    r = call(s, inv("run.set_param", {{"name", "lr"}, {"value", 0.02}}));
    REQUIRE(r.ok);
    CHECK(r.result()["pending"] == true);
    r = call(s, inv("run.action", {{"name", "evaluate"}}));
    CHECK(r.error.code == cb::kRunUnknownAction);

    // An mcp client's request waits for the person's card, then runs.
    auto held = s.queue().submit(inv("run.set_param", {{"name", "lr"}, {"value", 0.03}}, cb::CommandOrigin::mcp));
    const auto request = held.get();
    REQUIRE(request.error.code == "command.needs_approval");
    const auto& id = request.approval;
    REQUIRE_FALSE(id.empty());
    REQUIRE(call(s, inv("run.state")).ok);
    {
        std::lock_guard<std::mutex> lock(link.m);
        REQUIRE(link.sent.size() == 1);
        CHECK(link.sent[0].value == "0.02");
    }
    REQUIRE(s.queue().approve(id).get().ok);
    REQUIRE(s.queue().approval_outcome(id));
    CHECK(s.queue().approval_outcome(id)->ok);
    std::lock_guard<std::mutex> lock(link.m);
    REQUIRE(link.sent.size() == 2);
    CHECK(link.sent[1].value == "0.03");
}

TEST_CASE("app session: the run bar shows why the command layer refused a click") {
    TempDir t("run-bar");
    // The frame thread owns the session, thus the test plays the frame loop itself.
    const auto frames_until = [](AppSession& app, const std::function<bool()>& done) {
        while (!done()) app.frame();
    };
    FakeLink link;
    caliper_host::JobSystem jobs;
    std::ostringstream err;
    const auto start = [&](AppSession& app, const std::string& workspace) {
        AppSession::Hooks hooks;
        hooks.err = &err;
        hooks.run_job = [&jobs](const std::string& label, std::function<void()> fn) {
            return jobs.submit(label, std::move(fn)).refusal;
        };
        app.set_run_link(&link);
        app.start(options(workspace, false), hooks);
    };
    const auto shown = [&] { return !link.shown.empty(); };
    {
        AppSession app;
        start(app, t.str("ws"));
        // The first click opens the workspace and keeps its place until then.
        app.submit_run_control("run", "evaluate", {}, 0, false);
        frames_until(app, shown);
        auto [op, name, why, same] = link.next_refusal();
        CHECK(op == "run");
        CHECK(name == "evaluate");
        CHECK_FALSE(why.empty());
        CHECK(same);
        // A click that belongs to a script that left does not mark the parameter of the next one.
        app.submit_run_control("set", "lr", caliper_net::Json(0.02), 0, false);
        link.session = "second";
        frames_until(app, shown);
        std::tie(op, name, why, same) = link.next_refusal();
        CHECK(op == "set");
        CHECK_FALSE(same);
        CHECK(link.sent.empty());
        // A success leaves the bar alone.
        app.submit_run_control("run", "save", {}, 0, false);
        frames_until(app, [&] { return !link.sent.empty(); });
        CHECK_FALSE(shown());
        app.close();
    }
    write_text(t.str("file"), "not a folder");
    AppSession app;
    start(app, t.str("file"));
    app.submit_run_control("pause", "", {}, 0, false);
    frames_until(app, shown);
    CHECK(std::get<2>(link.next_refusal()) == app.open_error());
    // The second click tries the open again, and the bar shows the reason of that try.
    app.submit_run_control("pause", "", {}, 0, false);
    frames_until(app, shown);
    CHECK(std::get<2>(link.next_refusal()) == app.open_error());
    app.close();
}

namespace {

// The source of a run bar. It records each request that passes by the session.
struct BarSource final : caliper_live::Source {
    caliper_live::Controls ctl;
    std::vector<std::string> direct;
    std::string label() const override { return "first"; }
    std::string script() const override { return "train.py"; }
    std::uint64_t start_unix_ms() const override { return 0; }
    std::int32_t producer_pid() const override { return 0; }
    bool producer_alive() override { return true; }
    bool sync(std::vector<caliper_live::SourceView>*) override { return false; }
    bool take(std::uint64_t, std::uint64_t, caliper_live::Snapshot*) override { return false; }
    void release_prev(std::uint64_t) override {}
    void unclaim(std::uint64_t) override {}
    void drew(std::uint64_t, std::uint64_t, std::uint64_t) override {}
    std::uint64_t producer_dropped(std::uint64_t) override { return 0; }
    void heartbeat() override {}
    bool controls(caliper_live::Controls* out) override {
        *out = ctl;
        return true;
    }
    caliper_live::ControlAccess control_access() override { return {true, ""}; }
    std::uint32_t send_control(const std::string& op, const std::string&, const caliper_net::Json&, std::uint32_t,
                               std::string*) override {
        direct.push_back(op);
        return static_cast<std::uint32_t>(direct.size());
    }
};

// Draws one frame of the run bar without a window or a renderer, and presses the button `pressed`.
void draw_bar(caliper_live::RunControls& bar, caliper_live::ControlsLook look, const std::string& pressed) {
    look.button = [&](const char* label, bool enabled, const char*) { return enabled && pressed == label; };
    ImGui::NewFrame();
    ImGui::Begin("bar");
    caliper_live::draw_run_bar(bar, look, 1080);
    ImGui::End();
    ImGui::Render();
}

}  // namespace

TEST_CASE("app session: each press on the run bar is one command of the session") {
    TempDir t("run-bar-commands");
    FakeLink link;
    AppSession app;
    std::ostringstream err;
    caliper_host::JobSystem jobs;
    AppSession::Hooks hooks;
    hooks.err = &err;
    hooks.run_job = [&jobs](const std::string& label, std::function<void()> fn) {
        return jobs.submit(label, std::move(fn)).refusal;
    };
    app.set_run_link(&link);
    app.start(options(t.str("ws")), hooks);

    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGuiContext* context = ImGui::CreateContext();
    ImGui::SetCurrentContext(context);
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.DisplaySize = ImVec2(1100, 200);
    BarSource source;
    source.ctl = link.ctl;
    caliper_live::RunControls bar;
    bar.update(&source, 1);
    caliper_live::ControlsLook look;
    look.submit = app.run_bar_submit();
    struct Press {
        std::string button, op, name;
    };
    for (const auto& [button, op, name] :
         std::vector<Press>{{"Pause", "pause", ""}, {"Step", "step", ""}, {"save", "run", "save"}}) {
        CAPTURE(button);
        draw_bar(bar, look, button);
        CHECK(link.sent.empty());   // the frame submits, and only the drain sends
        while (link.sent.empty()) app.frame();
        REQUIRE(link.sent.size() == 1);
        CHECK(link.sent[0].op == op);
        CHECK(link.sent[0].name == name);
        link.sent.clear();
    }
    CHECK(source.direct.empty());
    ImGui::DestroyContext(context);
    ImGui::SetCurrentContext(previous);
    const std::string workspace = app.session()->workspace();
    app.close();
    std::vector<std::string> names;
    for (const auto& e : cb::read_journal(workspace + "/journal/commands.jsonl").events) names.push_back(e.name);
    CHECK(names == std::vector<std::string>{"run.pause", "run.pause", "run.action"});
}

TEST_CASE("app session: semantic probe metadata survives native commands") {
    TempDir temp("probe-metadata");
    FakeLink link;
    caliper_host::AppRunControl control;
    control.set_link(&link);
    auto opened = cb::Session::open(caliper_ui::luau_checks(), temp.str("workspace"));
    REQUIRE(opened.session);
    opened.session->set_run_control(&control);
    json expected = caliper_test::probe_descriptors();
    SUBCASE("Complete Metadata") {}
    SUBCASE("Metadata Fields Are Optional") {
        expected[2].erase("pattern");
        expected[3].erase("probe");
        expected[4].erase("layer");
    }
    const std::string text = json{{"points", expected}, {"active", json::array()}}.dump();
    std::string why;
    REQUIRE(caliper_net::Json::parse(text.data(), text.size(), &link.ctl.interventions, &why));
    cb::CommandInvocation command;
    command.name = "intervene.points";
    command.args = json::object();
    command.origin = cb::CommandOrigin::mcp;
    const auto reply = opened.session->invoke(command);
    REQUIRE_MESSAGE(reply.ok, reply.error.message);
    CHECK(reply.result().at("points") == expected);
    const auto* descriptor = cb::find_command_descriptor(command.name);
    REQUIRE(descriptor);
    CHECK(cb::validate_command_value(descriptor->result, reply.result()).ok());
    command.args = {{"match", "model.layers.*"}};
    const auto filtered = opened.session->invoke(command);
    REQUIRE(filtered.ok);
    CHECK(filtered.result().at("points") == json::array({expected[7], expected[8]}));
}

TEST_CASE("app session: intervention discriminators survive the attached route") {
    TempDir temp("intervention-discriminators");
    FakeLink link;
    const auto records = caliper_test::intervention_records();
    link.ctl.interventions = caliper_test::intervention_controls(records).interventions;
    caliper_host::AppRunControl control(&link);
    auto opened = cb::Session::open(caliper_ui::luau_checks(), temp.str("workspace"));
    REQUIRE(opened.session);
    opened.session->set_run_control(&control);
    const auto interventions = caliper_test::check_intervention_records(control, *opened.session, records);
    for (const auto& intervention : interventions) REQUIRE(control.intervene_set(intervention).ok());
    REQUIRE(link.sent.size() == interventions.size());
    for (std::size_t index = 0; index < link.sent.size(); ++index) {
        CHECK(link.sent[index].op == "intervene");
        CHECK(json::parse(link.sent[index].value).at("set") == cb::intervention_set_spec(interventions[index]));
    }
}
