// Approval Review Tests
#include "app/builder/approval_cards.h"
#include "app/builder/tests/runs_pane_fake_runner.h"
#include "runtime/blueprint_runtime/approval_strip.h"
#include "runtime/blueprint_runtime/diff_line.h"
#include "support/approval_cards_fixture.h"
#include "support/library_host.h"

#include <core/commands/command.h>
#include <core/commands/queue.h>
#include <core/session/approval_card.h>
#include <core/session/runner_commands.h>
#include <core/session/session.h>

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace caliper_host;
using approval_cards_test::line_for;
using approval_cards_test::ready;
using approval_cards_test::Rig;
using blueprint_test::ok;
using caliper_builder::CommandInvocation;
using caliper_builder::CommandOrigin;

TEST_CASE("approval cards: a destructive command's card says what is lost, and an api call has no time limit") {
    Rig r("destructive");
    ok(*r.s, "instrument.save");
    auto f = r.submit("instrument.save", {{"overwrite", true}});
    // loader.delete from the api origin answers at once and stays pending.
    CommandInvocation del;
    del.name = "loader.delete";
    del.args = {{"id", "m"}};
    del.origin = CommandOrigin::api;
    auto g = r.s->queue().submit(del);
    r.frame();
    REQUIRE(ready(g));
    CHECK(g.get().error.code == "command.needs_approval");
    REQUIRE(r.cards->cards().size() == 2);
    const ApprovalCard& save = r.cards->cards()[0];
    const ApprovalCard& gone = r.cards->cards()[1];
    CHECK(save.what == "instrument.save \xC2\xB7 board");
    // An overwrite is approved by its content: the card shows the diff of the
    // file it would write (empty here, the same content), not a loss line.
    CHECK(save.review);
    CHECK(save.loss.empty());
    CHECK(save.diff.empty());
    CHECK(gone.who == "Caliper API");
    CHECK(gone.what == "loader.delete \xC2\xB7 m");
    CHECK(gone.loss == "Loader m and its tables deleted");
    CHECK(r.cards->waiting() == 2);
    CHECK(r.cards->approve(save.id));
    CHECK(r.cards->deny(gone.id));
    r.frame();
    REQUIRE(ready(f));
    CHECK(r.outcome(f).ok);
    CHECK(r.cards->waiting() == 0);
    CHECK(r.s->queue().approval_outcome(r.cards->cards()[1].id)->error.code == "command.denied");
    CHECK(r.activity.size() == 4);
}

TEST_CASE("approval cards: an approval made void by a change of what the card showed is reissued, not failed") {
    Rig r("reissued");
    ok(*r.s, "instrument.save");
    // An outside agent overwrites the saved instrument: held, with the content.
    auto f = r.submit("instrument.save", {{"overwrite", true}});
    r.frame();
    const std::string first = r.only().id;
    // The open blueprint changes while the card waits; the person approves the card.
    ok(*r.s, "panel.patch", {{"id", "curves"}, {"patch", {{"title", "Changed"}}}});
    CHECK(r.cards->approve(first));
    r.frame();
    // The old card is gone without an outcome; a new card waits for the new
    // content, and the call still waits.
    REQUIRE(r.cards->cards().size() == 1);
    const ApprovalCard& second = r.only();
    CHECK(second.id != first);
    CHECK(second.state == ApprovalState::waiting);
    CHECK(second.name == "instrument.save");
    CHECK(r.cards->waiting() == 1);
    CHECK(ready(f));
    CHECK(r.err.str().find("[approval] " + first + " instrument.save (mcp) reissued as " + second.id) != std::string::npos);
    CHECK(r.err.str().find("failed") == std::string::npos);
    CHECK(r.err.str().find("history.conflict") == std::string::npos);
    // Approving the new card completes the call.
    const std::string second_id = second.id;
    CHECK(r.cards->approve(second_id));
    r.frame();
    REQUIRE(ready(f));
    CHECK(r.outcome(f).ok);
    CHECK(r.cards->waiting() == 0);
}

TEST_CASE("approval cards: a new panel's card lists its keys, and the origins read as nouns") {
    Rig r("create");
    auto f = r.submit("panel.create", {{"id", "rows"}, {"primitive", "table"}, {"title", "Rows"},
                                       {"bind", {{"rows", "m"}}}});
    r.frame();
    const ApprovalCard& c = r.only();
    CHECK(c.what == "panel.create \xC2\xB7 Rows");
    const WidgetDiffLine* p = line_for(c, "primitive");
    REQUIRE(p);
    CHECK(p->kind == WidgetDiffLine::Kind::added);
    CHECK(p->after == "\"table\"");
    CHECK(line_for(c, "bind.rows"));
    CHECK(line_for(c, "panel rows") == nullptr);
    CHECK(c.panels.empty());   // no panel of the open blueprint changes
    r.cards->approve(c.id);
    r.frame();
    REQUIRE(ready(f));
    CHECK(r.outcome(f).ok);
    CHECK(r.open_json().dump().find("\"rows\"") != std::string::npos);

    CommandInvocation inv;
    inv.origin = CommandOrigin::agent;
    CHECK(caliper_builder::approval_who(inv) == "Side chat");
    inv.preview = "widget-1";
    CHECK(caliper_builder::approval_who(inv) == "Caliper AI");
    inv.origin = CommandOrigin::api;
    CHECK(caliper_builder::approval_who(inv) == "Caliper API");
    // The app's own UI, and its browser page (client browser) by the product's name.
    CommandInvocation person;
    person.origin = CommandOrigin::ui;
    CHECK(caliper_builder::approval_who(person) == "App");
    person.client = "browser";
    CHECK(caliper_builder::approval_who(person) == "Caliper Web");
    inv.name = "history.undo";
    inv.args = {{"steps", 2}};
    CHECK(caliper_builder::approval_what(inv, nullptr) == "history.undo \xC2\xB7 2 steps");
    CHECK(caliper_builder::approval_loss(inv) == "2 steps undone");
    inv.name = "loader.run";
    inv.args = {{"id", "rows"}};
    CHECK(caliper_builder::approval_loss(inv) == "Tables of loader rows replaced");
}

TEST_CASE("approval cards: a run command's card states the change and the script, and its rules name the target") {
    CommandInvocation set;
    set.name = "run.set_param";
    set.args = {{"name", "lr"}, {"value", 0.001}};
    set.origin = CommandOrigin::mcp;
    CHECK(caliper_builder::approval_what(set, nullptr) == "run.set_param \xC2\xB7 lr");
    CHECK(caliper_builder::approval_run_text(set, "train.py") == "Set parameter lr to 0.001 in train.py. The change applies at the next step.");
    CommandInvocation act;
    act.name = "run.action";
    act.args = {{"name", "save"}};
    CHECK(caliper_builder::approval_run_text(act, "train.py") == "Run action save in train.py at the next step.");
    CommandInvocation p;
    p.name = "run.pause";
    p.args = {{"op", "pause"}};
    CHECK(caliper_builder::approval_run_text(p, "train.py") == "Pause train.py at the next step.");
    p.args = {{"op", "resume"}};
    CHECK(caliper_builder::approval_run_text(p, "") == "Resume the attached script.");
    p.args = {{"op", "step"}, {"count", 5}};
    CHECK(caliper_builder::approval_run_text(p, "train.py") == "Run 5 steps of train.py, then pause.");
    CHECK(caliper_builder::approval_run_text(act, "x").size() > 0);
    CHECK(approval_always_label("run.set_param:lr") == "Always allow changes of lr");
    CHECK(approval_session_label("run.set_param:lr") == "Allow changes of lr for this session");
    CHECK(approval_always_label("run.action:save") == "Always allow action save");
    CHECK(approval_always_label("run.pause") == "Always allow run.pause");
    CHECK(approval_session_label("panel.patch") == "Allow always for this session");
}

TEST_CASE("approval cards: an intervention's card states the point and the script, and its rule names the point") {
    CommandInvocation set;
    set.name = "intervene.set";
    set.args = {{"point", "head"}, {"op", "ablate"}};
    set.origin = CommandOrigin::mcp;
    CHECK(caliper_builder::approval_run_text(set, "train.py") == "Ablate head in train.py from the next step.");
    CommandInvocation clear;
    clear.name = "intervene.clear";
    clear.args = {{"all", true}};
    CHECK(caliper_builder::approval_run_text(clear, "") == "Clear every intervention in the attached script at the next step.");
    CHECK(approval_session_label("intervene.set:head") == "Allow interventions on head for this session");
}

TEST_CASE("approval cards: the card of app.launch names the instrument and its library file") {
    Rig r("launch-card");
    const std::string library = r.ws + "/libviewer.so";
    std::ofstream(library) << "first build";
    auto host = std::make_shared<caliper_test::LibraryHost>(library);
    r.s->set_host(host);
    auto launch = r.submit("app.launch", {{"id", host->kId}});
    r.frame();
    const ApprovalCard& card = r.only();
    CHECK(card.what == "app.launch \xC2\xB7 com.example.viewer");
    REQUIRE(card.body_lines.size() == 2);
    CHECK(card.body_lines[0] == "Native code: " + library);
    CHECK(card.body_lines[1] == "The library runs with your rights on this computer.");
    CHECK(card.detail.find(library) != std::string::npos);
    CHECK_FALSE(card.rules);
    CHECK(host->starts == 0);
    r.cards->approve(card.id);
    r.frame();
    CHECK(r.outcome(launch).ok);
    CHECK(host->starts == 1);
}

TEST_CASE("approval cards: Details shows when no Python interpreter was found") {
    runs_panel_test::FakeRunner runner;
    Rig r("missing-interpreter");
    std::ofstream(r.ws + "/train.py") << "print('x')\n";
    r.s->set_model_runner(&runner);
    auto result = r.submit("run.start", {{"script", "train.py"}}, CommandOrigin::mcp);
    r.frame();

    const ApprovalCard& card = r.only();
    REQUIRE_FALSE(card.body_lines.empty());
    CHECK(card.body_lines.front() == "No Python interpreter was found.");
    CHECK(card.detail.find("No Python interpreter was found.\nStart train.py") == 0);
    REQUIRE(r.cards->deny(card.id));
    r.frame();
    CHECK(r.outcome(result).error.code == "command.denied");
}

TEST_CASE("approval cards: a cached or pending run.start card keeps its bound interpreter and invalidates on path or source changes") {
    Rig r("run-start-interpreter");
    std::ofstream(r.ws + "/train.py") << "print('x')\n";
    runs_panel_test::FakeRunner runner;
    r.s->set_model_runner(&runner);
    struct Guard {
        caliper_builder::Session& s;
        ~Guard() { s.set_model_runner(nullptr); }
    } guard{*r.s};

    const caliper_builder::RunInterpreter initial{r.ws + "/python-a", "workspace"};
    const std::string other_path = r.ws + "/python-b";
    std::ofstream(std::filesystem::u8path(initial.path)) << "# Interpreter fixture\n";
    std::ofstream(std::filesystem::u8path(other_path)) << "# Interpreter fixture\n";
    const std::vector<std::pair<std::string, caliper_builder::RunInterpreter>> mutations = {
        {"source->environment", {initial.path, "environment"}},
        {"path", {other_path, "workspace"}},
    };

    // The card shows the initial interpreter. Then the interpreter changes
    // before approval. Approving starts nothing and reissues a card naming the updated interpreter.
    for (const auto& item : mutations) {
        const std::string& label = item.first;
        const caliper_builder::RunInterpreter& changed = item.second;
        CAPTURE(label);
        runner.interp = initial;
        auto fut = r.submit("run.start", {{"script", "train.py"}}, CommandOrigin::mcp);
        r.frame();
        const ApprovalCard first = r.only();
        CHECK(first.detail.find("Python: " + caliper_builder::run_card_field_text(initial.path) + "\nSource: workspace "
                                "(The workspace chose it with its .venv folder.)\n") == 0);

        runner.interp = changed;
        REQUIRE(r.cards->approve(first.id));
        r.frame();
        CHECK(ready(fut));
        CHECK(runner.starts.empty());
        const ApprovalCard reissued = r.only();
        CHECK(reissued.id != first.id);
        CHECK(reissued.state == ApprovalState::waiting);
        CHECK(reissued.detail.find(caliper_builder::run_card_field_text(changed.path)) != std::string::npos);
        CHECK(reissued.detail.find(caliper_builder::run_interpreter_source_text(changed.source)) != std::string::npos);

        REQUIRE(r.cards->approve(reissued.id));
        r.frame();
        REQUIRE(ready(fut));
        CHECK(r.outcome(fut).ok);
        REQUIRE(runner.starts.size() == 1);
        CHECK(runner.starts[0].reviewed_interpreter == std::optional<caliper_builder::RunInterpreter>(changed));
        runner.starts.clear();
        r.frame(ApprovalCards::kKeepDecided + 0.1);
        CHECK(r.cards->cards().empty());
    }

    // The API also receives a new ID if the interpreter changes before
    // the first frame that draws the card.
    runner.interp = initial;
    CommandInvocation inv;
    inv.name = "run.start";
    inv.origin = CommandOrigin::api;
    inv.args = {{"script", "train.py"}};
    auto parked = r.s->queue().submit(inv);
    r.s->queue().drain();
    REQUIRE(ready(parked));
    REQUIRE(parked.get().error.code == "command.needs_approval");

    // Mutate interpreter BEFORE the card is even read by ApprovalCards.
    runner.interp = {initial.path, "environment"};
    r.cards->sync(r.s.get(), false, r.now += 0.2);
    const ApprovalCard shown = r.only();
    CHECK(shown.detail.find("The workspace chose it with its .venv folder.") != std::string::npos);
    CHECK(shown.detail.find("CALIPER_RUN_PYTHON") == std::string::npos);

    REQUIRE(r.cards->approve(shown.id));
    r.frame();
    CHECK(runner.starts.empty());
    const ApprovalCard settled = r.only();
    CHECK(settled.state == ApprovalState::waiting);
    CHECK(settled.id != shown.id);
    REQUIRE(r.s->queue().approval_outcome(shown.id));
    CHECK(r.s->queue().approval_outcome(shown.id)->approval == settled.id);
}
