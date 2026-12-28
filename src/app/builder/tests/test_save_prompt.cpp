// A canceled action must not run when the next frame checks the document.
#include "app/builder/save_prompt.h"

#include <doctest/doctest.h>

#include <string>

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
