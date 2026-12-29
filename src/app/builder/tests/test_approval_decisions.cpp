// Approval Decision Tests
#include "app/builder/approval_cards.h"
#include "runtime/blueprint_runtime/approval_strip.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/diff_card.h"
#include "runtime/blueprint_runtime/diff_line.h"
#include "runtime/blueprint_runtime/layout_rect.h"
#include "runtime/ui/work_area.h"
#include "support/approval_cards_fixture.h"

#include <core/commands/command.h>
#include <core/commands/journal.h>
#include <core/commands/permissions.h>
#include <core/commands/queue.h>
#include <core/session/events.h>
#include <core/session/frame_snapshot.h>
#include <core/session/session.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

using namespace caliper_host;
using approval_cards_test::line_for;
using approval_cards_test::ready;
using approval_cards_test::Rig;
using approval_cards_test::y_log_patch;
using blueprint_test::ok;
using caliper_builder::CommandInvocation;
using caliper_builder::CommandOrigin;
using caliper_builder::CommandResult;
using nlohmann::json;
using std::intptr_t;
using std::size_t;

TEST_CASE("approval cards: an mcp blueprint edit waits as a card with its diff, and Approve applies it") {
    Rig r("approve");
    auto f = r.submit("panel.patch", y_log_patch(false));
    r.frame();
    const ApprovalCard& c = r.only();
    CHECK(c.state == ApprovalState::waiting);
    CHECK(c.who == "Caliper MCP");
    CHECK(c.origin == "mcp");
    CHECK(c.what == "panel.patch \xC2\xB7 Loss and accuracy");
    CHECK(c.review);
    CHECK(c.loss.empty());
    const WidgetDiffLine* l = line_for(c, "y_log");
    REQUIRE(l);
    CHECK(l->before == "true");
    CHECK(l->after == "false");
    INFO(c.full_diff);
    CHECK(c.full_diff.find("y_log = true") != std::string::npos);
    CHECK(c.full_diff.find("y_log = false") != std::string::npos);
    CHECK(c.panels == std::vector<std::string>{"curves"});
    CHECK(r.cards->card_for_panel("curves") == &c);
    CHECK(r.cards->waiting() == 1);
    REQUIRE(r.activity.size() == 1);
    CHECK(r.activity[0] == std::array<std::string, 3>{"mcp approval", "panel.patch \xC2\xB7 Loss and accuracy", "waiting"});
    CHECK(r.err.str().find("[approval] ap-1 panel.patch (mcp) waiting") != std::string::npos);
    CHECK(ready(f));

    CHECK(r.activity.size() == 1);

    // Approve goes through the queue; the decision runs at the next drain.
    const auto before = r.s->frame_snapshot()->approvals->list;
    REQUIRE(before->pending.size() == 1);
    CHECK(r.cards->approve(c.id));
    CHECK(r.only().state == ApprovalState::deciding);
    CHECK_FALSE(r.cards->approve(c.id));
    CHECK_FALSE(r.cards->deny(c.id));
    CHECK(r.y_log() == true);
    r.frame();
    REQUIRE(ready(f));
    const CommandResult res = r.outcome(f);
    CHECK_MESSAGE(res.ok, res.error.code);
    CHECK(r.y_log() == false);
    CHECK(r.only().state == ApprovalState::approved);
    const auto after = r.s->frame_snapshot()->approvals->list;
    CHECK(after->pending.empty());
    REQUIRE(after->outcome(r.only().id));
    CHECK(after->outcome(r.only().id)->ok);
    CHECK_FALSE(before->outcome(r.only().id));
    CHECK(before->pending.front().approval == r.only().id);
    CHECK(r.cards->waiting() == 0);
    CHECK(r.cards->card_for_panel("curves") == nullptr);
    REQUIRE(r.activity.size() == 2);
    CHECK(r.activity[1] == std::array<std::string, 3>{"mcp approval", "panel.patch \xC2\xB7 Loss and accuracy", "approved"});
    // The decided card stays a moment with its outcome, then goes.
    r.frame(1.0);
    CHECK(r.cards->cards().size() == 1);
    r.frame(1.1);
    CHECK(r.cards->cards().empty());
}

TEST_CASE("approval cards: a second client sees permission changes without rule data") {
    namespace cb = caliper_builder;
    using Action = cb::Session::WindowAction;
    Rig r("permission-events");
    auto& s = *r.s;
    const auto first = cb::read_journal(r.ws + "/journal/commands.jsonl").events.size();
    const auto cursor = s.events().latest();
    auto mode = s.submit_window_action(Action::set_mode, [&] {
        return s.set_agent_mode(cb::AgentPrincipal::chat, cb::AgentMode::read_only);
    });
    CHECK(s.agent_mode(cb::AgentPrincipal::chat) == cb::AgentMode::ask);
    auto edit = r.submit("panel.patch", y_log_patch(false));
    r.frame();
    REQUIRE(mode.get().ok);
    CHECK(s.agent_mode(cb::AgentPrincipal::chat) == cb::AgentMode::read_only);
    REQUIRE(r.cards->allow_always(r.only().id, true));
    CHECK(s.saved_agent_rules().empty());
    r.frame();
    REQUIRE(r.outcome(edit).ok);
    REQUIRE(s.saved_agent_rules().size() == 1);
    auto remove = s.submit_window_action(Action::remove_rule, [&] { return s.revoke_agent_rule({"mcp", "panel.patch"}); });
    cb::CommandInvocation watch;
    watch.name = "events.wait";
    watch.args = {{"cursor", cursor}, {"session", s.events().session()}, {"kinds", {"window"}}, {"follow", true}};
    watch.origin = cb::CommandOrigin::api;
    watch.connection = "observer";
    auto seen = s.queue().submit(watch);
    r.frame();
    REQUIRE(remove.get().ok);
    CHECK(s.saved_agent_rules().empty());
    const auto result = seen.get();
    REQUIRE_MESSAGE(result.ok, result.error.message);
    const auto& changes = result.result().at("events");
    REQUIRE(changes.size() == 3);
    for (auto event : changes) {
        for (auto field : {"seq", "time", "origin", "kind", "panel", "view"}) event.erase(field);
        CHECK(event == json{{"command", "window.permissions"}});
    }
    const auto journal = cb::read_journal(r.ws + "/journal/commands.jsonl");
    REQUIRE(journal.error.ok());
    std::vector<std::string> names;
    for (auto i = first; i < journal.events.size(); ++i) {
        const auto& event = journal.events[i];
        if (event.name.rfind("window.", 0) != 0) continue;
        CHECK(event.ok);
        CHECK(event.origin == cb::CommandOrigin::ui);
        CHECK(event.args.empty());
        names.push_back(event.name);
    }
    CHECK(names == std::vector<std::string>{"window.set_mode", "window.add_rule", "window.remove_rule"});
    for (const auto& name : names) {
        watch.name = name;
        watch.args = json::object();
        CHECK_FALSE(s.invoke(watch).ok);
    }
}

TEST_CASE("approval cards: a governed agent's card offers its rules; Always allow saves one and approves") {
    Rig r("rules");
    // An mcp client's edit: the card offers the three answers.
    auto f = r.submit("panel.patch", y_log_patch(false));
    r.frame();
    CHECK(r.only().rules);
    CHECK(std::string(approval_approve_label(true)) == "Allow once");
    CHECK(approval_always_label("panel.patch") == "Always allow panel.patch");
    // A rule that the file does not take leaves the card, and the card states why.
    const std::string file = r.root + "/agent-permissions.json";
    std::ofstream(file) << "{";
    const size_t warnings = r.only().warnings.size();
    const auto cursor = r.s->events().latest();
    for (int click = 0; click < 2; ++click) {
        CHECK(r.cards->allow_always(r.only().id, true));
        r.frame();
    }
    CHECK(r.only().state == ApprovalState::waiting);
    REQUIRE(r.only().warnings.size() == warnings + 1);
    CHECK(r.only().warnings.back().rfind("permissions.read_failed: ", 0) == 0);
    // The permissions did not change, thus no other client hears of a change.
    CHECK(r.s->events().read(cursor, {{caliper_builder::EventKind::window}, {}}, 1).events.empty());
    const auto journal = caliper_builder::read_journal(r.ws + "/journal/commands.jsonl");
    REQUIRE_FALSE(journal.events.empty());
    CHECK(journal.events.back().name == "window.add_rule");
    CHECK(journal.events.back().error == "permissions.read_failed");
    std::filesystem::remove(file);
    CHECK(r.cards->allow_always(r.only().id, true));
    r.frame();
    REQUIRE(ready(f));
    CHECK(r.outcome(f).ok);
    CHECK(r.s->saved_agent_rules() == std::vector<caliper_builder::AgentRule>{{"mcp", "panel.patch"}});
    // The next one runs without a card.
    auto g = r.submit("panel.patch", y_log_patch(true));
    r.frame(1.5);
    REQUIRE(ready(g));
    CHECK(g.get().ok);
    // The widget agent's card (an edit into nothing but the open blueprint, client
    // widget) offers none, and its rule answer is refused.
    CommandInvocation w;
    w.name = "panel.patch";
    w.args = y_log_patch(false);
    w.origin = CommandOrigin::agent;
    w.client = "widget";
    auto h = r.s->queue().submit(std::move(w));
    r.frame(1.5);
    REQUIRE(r.cards->waiting() == 1);
    const ApprovalCard* wc = nullptr;
    for (const ApprovalCard& c : r.cards->cards())
        if (c.state == ApprovalState::waiting) wc = &c;
    REQUIRE(wc);
    CHECK_FALSE(wc->rules);
    CHECK_FALSE(r.cards->allow_always(wc->id, false));
    CHECK(r.cards->deny(wc->id));
    r.frame();
    CHECK(r.outcome(h).error.code == "command.denied");
    // The layout gives the rule answers a row of their own above the buttons.
    ApprovalLayoutInput in;
    in.width = 1440;
    in.window_h = 900;
    ApprovalCardShape shape;
    shape.who = "Caliper MCP";
    shape.rules = true;
    shape.what_command = "panel.patch";
    in.cards = {shape};
    const WidgetMeasure measure = [](const std::string& t, WidgetFont) { return 7.0f * (float)t.size(); };
    const ApprovalStripLayout lay = layout_approval_strip(in, ApprovalLayoutMetrics{}, measure);
    REQUIRE(lay.cards.size() == 1);
    const ApprovalCardLayout& cl = lay.cards[0];
    CHECK_FALSE(cl.session.empty());
    CHECK_FALSE(cl.always.empty());
    CHECK(cl.session.bottom() <= cl.approve.y);
    CHECK(cl.always.x >= cl.session.right());
    CHECK(cl.always.right() <= cl.card.right());
}

TEST_CASE("approval cards: Deny answers command.denied and leaves the blueprint") {
    Rig r("deny");
    auto f = r.submit("panel.patch", y_log_patch(false));
    r.frame();
    CHECK(r.cards->deny(r.only().id));
    r.frame();
    REQUIRE(ready(f));
    CHECK(r.outcome(f).error.code == "command.denied");
    CHECK(r.y_log() == true);
    CHECK(r.only().state == ApprovalState::denied);
    CHECK(r.activity.back()[2] == "denied");
    CHECK(std::string(approval_state_tag(r.only().state)) == "DENIED");
}

TEST_CASE("approval cards: cancelling the command withdraws its card") {
    Rig r("cancel");
    auto call = r.submit("panel.patch", y_log_patch(false));
    r.frame();
    const auto request = call.get();
    REQUIRE(request.approval == r.only().id);
    auto cancelled = r.submit("approval.cancel", {{"approval", request.approval}});
    r.frame();
    CHECK(cancelled.get().ok);
    CHECK(r.cards->waiting() == 0);
    CHECK(r.only().state == ApprovalState::withdrawn);
    CHECK(r.activity.back()[2] == "cancelled");
    CHECK(r.y_log() == true);
}

TEST_CASE("approval cards: an edit that conflicts after the blueprint changed underneath answers history.conflict") {
    Rig r("conflict");
    auto f = r.submit("panel.patch", y_log_patch(false));
    r.frame();
    const std::string id = r.only().id;
    // The person makes the same change first, so the shown change no longer
    // applies as it was shown.
    ok(*r.s, "panel.patch", y_log_patch(false));
    CHECK(r.cards->approve(id));
    r.frame();
    REQUIRE(ready(f));
    const CommandResult refusal = r.outcome(f);
    CHECK(refusal.error.code == "history.conflict");
    CHECK(r.only().state == ApprovalState::conflict);
    CHECK(r.only().error == "history.conflict");
    CHECK(r.activity.back()[2] == "history.conflict");
    CHECK(std::string(approval_state_tag(ApprovalState::conflict)) == "CONFLICT");
    // The card keeps the reason in the session's words, until the next card comes.
    CHECK(r.only().refused());
    CHECK_FALSE(r.only().message.empty());
    CHECK(r.only().message == refusal.error.message);
    r.frame(3600.0);
    CHECK(r.only().id == id);
    auto next = r.submit("panel.patch", y_log_patch(true));
    r.frame();
    CHECK(r.only().state == ApprovalState::waiting);
    CHECK(r.only().id != id);
}

TEST_CASE("approval cards: the strip shows why an approved command did not run until the person's next press") {
    Rig r("refusal-strip");
    ImGuiContext* context = ImGui::CreateContext();
    struct Guard {
        ImGuiContext* c;
        ~Guard() { ImGui::DestroyContext(c); }
    } guard{context};
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(420.0f, 900.0f);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    ApprovalStrip strip(*r.cards);
    const auto draw = [&](double dt = 0.2) {
        r.frame(dt);
        strip.frame(r.now);
        ImGui::NewFrame();
        strip.draw();
        ImGui::Render();
        for (ImTextureData* tex : ImGui::GetPlatformIO().Textures) {
            if (tex->Status != ImTextureStatus_WantCreate && tex->Status != ImTextureStatus_WantUpdates) continue;
            tex->SetTexID((ImTextureID)(intptr_t)1);
            tex->SetStatus(ImTextureStatus_OK);
        }
    };
    const auto press = [&](bool down) { io.AddMouseButtonEvent(ImGuiMouseButton_Left, down); };
    const auto drawn = [] {
        const ImGuiWindow* window = ImGui::FindWindowByName("##caliper_approvals");
        return window && window->Active;
    };
    // The area with the reason, a child of the strip.
    const auto reason = []() -> const ImGuiWindow* {
        for (const ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
            if (w->Active && std::string(w->Name).find("##approval.card.warnings") != std::string::npos) return w;
        return nullptr;
    };
    io.AddMousePosEvent(20.0f, 20.0f);   // a press outside the strip counts too

    // The strip opens when a card waited for the open delay.
    const auto open_strip = [&] {
        draw();
        draw(2 * JobsTrayPresence::kOpenDelay);
        REQUIRE(strip.shown_waiting() == 1);
    };
    auto call = r.submit("panel.patch", y_log_patch(false));
    open_strip();
    ok(*r.s, "panel.patch", y_log_patch(false));   // the shown change no longer applies
    REQUIRE(r.cards->approve(r.only().id));

    // A press in the frame that brings the refusal does not close it, because the person has not seen it.
    press(true);
    draw();
    REQUIRE(r.only().refused());
    press(false);
    draw(3600.0);
    draw(3600.0);
    REQUIRE(r.only().refused());
    CHECK(drawn());
    const ImGuiWindow* area = reason();
    REQUIRE(area);
    // The whole reason is on the card: more than one line at this width, and nothing to scroll.
    const BlueprintLook look = house_blueprint_look();
    const auto lines = wrap_card_text(r.only().message, area->Size.x, [&](const std::string& text) {
        return card_text_extent(look.ui, look.small_size, text).x;
    });
    CHECK(lines.size() > 1);
    CHECK(area->ContentSize.y == doctest::Approx(20.0f * (float)lines.size()));
    CHECK(area->ScrollMax.y == 0.0f);

    press(true);
    draw();
    CHECK(r.cards->cards().empty());
    CHECK_FALSE(drawn());
    press(false);
    draw();

    // An approved card has nothing to read. It goes as before, and a press does not close it earlier.
    auto good = r.submit("panel.patch", y_log_patch(true));
    open_strip();
    REQUIRE(r.cards->approve(r.only().id));
    draw();
    REQUIRE(r.only().state == ApprovalState::approved);
    press(true);
    draw();
    CHECK(r.cards->cards().size() == 1);
    press(false);
    draw(ApprovalCards::kKeepDecided);
    CHECK(r.cards->cards().empty());
}

TEST_CASE("approval cards: nothing is read while a long command holds the registry") {
    Rig r("busy");
    auto f = r.submit("panel.patch", y_log_patch(false));
    r.s->queue().drain();
    r.frame(0.2, true);
    CHECK(r.cards->cards().empty());
    r.frame(0.2, false);
    CHECK(r.cards->waiting() == 1);
    // A decision can still enter the queue while the worker is busy.
    r.frame(0.2, true);
    CHECK(r.cards->approve(r.only().id));
    r.frame(0.2, true);
    CHECK(r.only().state == ApprovalState::deciding);
    r.frame(0.2, false);
    CHECK(r.only().state == ApprovalState::approved);
    REQUIRE(ready(f));
    // Without a session the cards go, silently.
    const size_t lines = r.activity.size();
    r.cards->sync(nullptr, false, r.now + 1.0);
    CHECK(r.cards->cards().empty());
    CHECK(r.activity.size() == lines);
}

TEST_CASE("approval cards: the test decisions file decides the oldest matching card") {
    Rig r("decisions");
    const std::string path = r.root + "/decisions.txt";
    { std::ofstream(path) << "approve panel.patch mcp\nbogus line\n"; }
    r.cards->set_decisions(path);
    auto a = r.submit("panel.patch", y_log_patch(false));
    r.frame();   // the card appears, the decision applies
    CHECK(r.only().state == ApprovalState::deciding);
    r.frame();
    REQUIRE(ready(a));
    CHECK(r.outcome(a).ok);
    CHECK(r.err.str().find("decision line ignored: bogus line") != std::string::npos);
    // A decision for another origin waits for a card of that origin.
    auto b = r.submit("panel.patch", y_log_patch(true));
    { std::ofstream(path, std::ios::app) << "deny panel.patch agent\ndeny panel.patch\n"; }
    r.frame();
    r.frame();
    r.frame();
    REQUIRE(ready(b));
    CHECK(r.outcome(b).error.code == "command.denied");
}
