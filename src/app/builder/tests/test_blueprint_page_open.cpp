// A window open must reach the event stream and the command journal.
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "blueprint_test_workspace.h"
#include "core/commands/command.h"
#include "core/commands/journal.h"
#include "core/commands/queue.h"
#include "core/session/events.h"
#include "core/session/session.h"
#include "support/builder/page_session.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <utility>

using namespace caliper_host;
using blueprint_test::HeadlessPageUi;
using blueprint_test::PageSession;
using blueprint_test::write_instrument;

TEST_CASE("blueprint page: a window open records the saved instrument and tells another client") {
    namespace cb = caliper_builder;
    const auto ws = blueprint_test::fresh_dir("window-open");
    write_instrument(ws, "meter", "Meter");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    auto& session = *fixture.app.session();
    cb::CommandInvocation watch;
    watch.name = "events.wait";
    watch.origin = cb::CommandOrigin::api;
    watch.connection = "observer";
    watch.args = {{"cursor", session.events().latest()}, {"session", session.events().session()},
                  {"kinds", {"blueprint"}}, {"follow", true}};
    fixture.open("meter");
    auto read = session.queue().submit(std::move(watch));
    session.queue().drain();  // A frame has a time budget, and it can end before it reaches this command.
    const auto result = read.get();
    REQUIRE_MESSAGE(result.ok, result.error.message);
    const auto& events = result.result().at("events");
    REQUIRE(events.size() == 1);
    CHECK(events.front().at("command") == "instrument.open");
    CHECK(events.front().at("instrument") == "meter");
    CHECK(events.front().at("origin") == "ui");
    const auto journal = cb::read_journal(session.workspace() + "/journal/commands.jsonl");
    REQUIRE(journal.events.size() == 1);
    CHECK(journal.events.front().name == "instrument.open");
    CHECK(journal.events.front().args.at("id") == "meter");
    CHECK(journal.events.front().origin == cb::CommandOrigin::ui);
    CHECK(journal.events.front().ok);
}
