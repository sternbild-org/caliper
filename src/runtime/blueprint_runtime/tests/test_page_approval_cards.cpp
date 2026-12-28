// Browser Approval Card Tests
#include "runtime/blueprint_runtime/approval_strip.h"
#include "runtime/blueprint_runtime/page_approval_cards.h"

#include <core/commands/command.h>
#include <core/error.h>
#include <core/session/page_snapshot.h>

#include <doctest/doctest.h>

#include <string>
#include <utility>
#include <vector>

using caliper_builder::CommandResult;
using caliper_host::ApprovalState;
using caliper_host::PageApprovalCards;

TEST_CASE("approval cards: a browser page gives each card the outcome that the app window gives it") {
    using caliper_builder::Error;
    PageApprovalCards page;
    caliper_builder::PageApprovals session;
    const auto wait = [&](const std::string& id) {
        session.waiting.push_back({id, "run.start", {"Caliper Web", "run.start \xC2\xB7 mnist.py", "", "detail", {"Python", "Start"}}});
    };
    const auto answer = [&](const std::string& id, CommandResult result) {
        session.waiting.clear();
        session.decided[id] = std::move(result);
    };
    wait("ap-1");
    page.read(session, 1.0);
    REQUIRE(page.cards().size() == 1);
    CHECK(page.cards()[0].state == ApprovalState::waiting);
    CHECK(page.cards()[0].body_lines == std::vector<std::string>{"Python", "Start"});
    CHECK_FALSE(page.cards()[0].rules);
    CHECK_FALSE(page.allow_always("ap-1", false));

    // One decision for each card. A decision that the app refused, or that did not reach it, gives the buttons back.
    CHECK(page.approve("ap-1"));
    CHECK_FALSE(page.deny("ap-1"));
    CHECK(page.cards()[0].state == ApprovalState::deciding);
    auto decisions = page.take_decisions();
    REQUIRE(decisions.size() == 1);
    CHECK(decisions[0].id == "ap-1");
    CHECK(decisions[0].approve);
    CHECK(page.take_decisions().empty());
    page.refuse_decision("ap-1", Error("", "This page has no connection with Caliper App."));
    CHECK(page.cards()[0].state == ApprovalState::waiting);
    CHECK(page.cards()[0].warnings == std::vector<std::string>{"This page has no connection with Caliper App."});
    CHECK(page.approve("ap-1"));
    page.read(session, 1.5);   // a snapshot from before the decision changes nothing
    CHECK(page.cards()[0].state == ApprovalState::deciding);

    CommandResult ran;
    ran.ok = true;
    answer("ap-1", ran);
    page.read(session, 2.0);
    CHECK(page.cards()[0].state == ApprovalState::approved);
    page.frame(3.9);
    CHECK(page.cards().size() == 1);
    page.frame(4.0);
    CHECK(page.cards().empty());

    // The content changed: the new card takes the place of the first one at once.
    wait("ap-2");
    page.read(session, 5.0);
    CommandResult reissued = CommandResult::failure("", Error("command.needs_approval", "The content changed."));
    reissued.approval = "ap-3";
    answer("ap-2", reissued);
    wait("ap-3");
    page.read(session, 6.0);
    page.frame(6.0);
    REQUIRE(page.cards().size() == 1);
    CHECK(page.cards()[0].id == "ap-3");

    // A refusal after the approval stays with its reason until the next card.
    answer("ap-3", CommandResult::failure("", Error("history.conflict", "The script changed.")));
    page.read(session, 7.0);
    page.frame(3600.0);
    REQUIRE(page.cards().size() == 1);
    CHECK(page.cards()[0].state == ApprovalState::conflict);
    CHECK(page.cards()[0].message == "The script changed.");
    wait("ap-4");
    page.read(session, 3601.0);
    REQUIRE(page.cards().size() == 1);
    answer("ap-4", CommandResult::failure("", Error("command.denied", "The person denied it.")));
    page.read(session, 3602.0);
    CHECK(page.cards()[0].state == ApprovalState::denied);
    page.frame(3604.0);
    CHECK(page.cards().empty());

    // A start that the app refused before it made a card.
    page.refuse_start("mnist.py", Error("run.script_refused", "There is no script mnist.py."), 3605.0);
    REQUIRE(page.cards().size() == 1);
    CHECK(page.cards()[0].refused());
    CHECK(page.waiting() == 0);
    CHECK(page.cards()[0].what == "run.start \xC2\xB7 mnist.py");
    CHECK(page.cards()[0].message == "There is no script mnist.py.");
    page.close_refused(page.cards()[0].id);
    CHECK(page.cards().empty());
    // The session has no answer to a card that it withdrew.
    wait("ap-5");
    page.read(session, 3606.0);
    session.waiting.clear();
    page.read(session, 3607.0);
    CHECK(page.cards()[0].state == ApprovalState::withdrawn);
}
