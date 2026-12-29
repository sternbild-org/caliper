// A canceled action must not run when the next frame checks the document.
#include "app/builder/app_session.h"
#include "app/builder/save_prompt.h"
#include "blueprint_test_workspace.h"

#include <doctest/doctest.h>

#include <functional>
#include <string>
#include <utility>

TEST_CASE("save prompt: Cancel drops only the action that waits for the check") {
    caliper_host::AppSession app;
    caliper_host::SavePrompt prompt;
    std::string action;
    REQUIRE(prompt.ask("open", [&] { action = "open"; }));
    REQUIRE(prompt.answer(caliper_builder::SaveAnswer::cancel));
    prompt.frame(app);
    CHECK(action.empty());
    CHECK_FALSE(prompt.waiting());

    REQUIRE(prompt.ask("quit", [&] { action = "quit"; }));
    CHECK(action.empty());
    prompt.frame(app);
    CHECK(action == "quit");
    CHECK_FALSE(prompt.waiting());
}

using caliper_host::AppSession;
using caliper_host::SavePrompt;

TEST_CASE("the save prompt offers Cancel as soon as the workspace check must wait") {
    AppSession app;
    AppSession::Options options;
    options.workspace = blueprint_test::fresh_dir("save-wait");
    AppSession::Hooks hooks;
    std::function<void()> open;
    hooks.run_job = [&](const auto&, auto work) { open = std::move(work); return std::string(); };
    app.start(options, std::move(hooks));
    app.ensure_open();

    SavePrompt prompt;
    bool closed = false;
    CHECK(prompt.hold_close(app, [&] { closed = true; }));
    CHECK(prompt.waiting_for_worker());
    prompt.frame(app);
    CHECK(prompt.waiting_for_worker());
    CHECK(prompt.answer("cancel"));
    open();
    app.frame();
    prompt.frame(app);
    CHECK_FALSE(prompt.waiting());
    CHECK_FALSE(closed);
}
