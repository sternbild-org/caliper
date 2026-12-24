#include "core/session/tests/runner_commands_fixture.h"
TEST_CASE("a link to a run script is refused before and after approval") {
    Fixture f("runner_links");
    // A link in the workspace to the script is refused too, as the card
    // would name the link and not the file that runs.
    std::filesystem::create_symlink("scripts/train.py", f.ws + "/link.py");
    CHECK(send(*f.s, "run.start", {{"script", "link.py"}}, CommandOrigin::mcp, "").error.code == kRunScriptRefused);
    // A link made after the card was approved refuses the start.
    std::filesystem::create_directories(f.ws + "/real");
    write_text(f.ws + "/real/train.py", "print('real')\n");
    std::filesystem::create_directories(f.ws + "/swap");
    write_text(f.ws + "/swap/train.py", "print('swap')\n");
    const CommandResult r = send(*f.s, "run.start", {{"script", "swap/train.py"}}, CommandOrigin::mcp, "");
    REQUIRE(r.error.code == "command.needs_approval");
    std::filesystem::remove_all(f.ws + "/swap");
    std::filesystem::create_directory_symlink("real", f.ws + "/swap");
    const CommandResult done = f.s->registry().approve(r.approval);
    CHECK(done.error.code == kRunScriptRefused);
    CHECK(f.s->registry().pending_approvals().empty());
    CHECK(f.runner.starts.empty());
}
