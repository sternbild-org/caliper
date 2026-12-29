// Managed Run Approval Text Tests
#include <core/commands/command.h>
#include <core/session/approval_card.h>
#include <core/session/runner_commands.h>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <string>

using caliper_builder::CommandInvocation;
using caliper_builder::CommandOrigin;
using nlohmann::json;

TEST_CASE("approval cards: the card of a piece command names the piece") {
    CommandInvocation inv;
    inv.name = "piece.save";
    inv.args = {{"name", "digit_ring"}};
    CHECK(caliper_builder::approval_what(inv, nullptr) == "piece.save \xC2\xB7 digit_ring");
    inv.name = "piece.update";
    inv.args = {{"piece", {{"name", "glow"}}}, {"base_version", 1}};
    CHECK(caliper_builder::approval_what(inv, nullptr) == "piece.update \xC2\xB7 glow");
}

TEST_CASE("approval cards: a start, a fork and a stop of a managed run state the script, its arguments and parameters") {
    CommandInvocation start;
    start.name = "run.start";
    start.origin = CommandOrigin::mcp;
    start.args = {{"script", "scripts/train.py"},
                  {"args", {"--epochs", "5"}},
                  {"params", json::array({{{"name", "lr"}, {"value", 0.01}}, {{"name", "opt"}, {"value", "adam"}}})}};
    CHECK(caliper_builder::approval_what(start, nullptr) == "run.start \xC2\xB7 scripts/train.py");
    CHECK(caliper_builder::approval_run_text(start, "") ==
          "Start scripts/train.py as a new managed run, with the arguments --epochs 5 and the parameters lr=0.01 "
          "opt=adam. The script runs as Python code on this computer.");
    start.args = {{"script", "train.py"}, {"id", "base"}};
    CHECK(caliper_builder::approval_run_text(start, "") ==
          "Start train.py as the managed run base, with no arguments and no parameters. The script runs as Python code "
          "on this computer.");
    CommandInvocation fork;
    fork.name = "run.fork";
    fork.args = {{"run", "base"}, {"params", json::array({{{"name", "lr"}, {"value", 0.001}}})}};
    CHECK(caliper_builder::approval_what(fork, nullptr) == "run.fork \xC2\xB7 base");
    CHECK(caliper_builder::approval_run_text(fork, "train.py") ==
          "Fork the run base at its next checkpoint, with the parameters lr=0.001. The fork runs train.py as Python "
          "code beside its parent.");
    fork.args = {{"run", "base"}};
    CHECK(caliper_builder::approval_run_text(fork, "") ==
          "Fork the run base at its next checkpoint, with no changed parameters. The fork runs its script as Python "
          "code beside its parent.");
    CommandInvocation stop;
    stop.name = "run.stop";
    stop.args = {{"run", "base"}};
    CHECK(caliper_builder::approval_run_text(stop, "") == "Stop the run base at its next checkpoint, and end its process after 10 seconds.");
    stop.args = {{"run", "base"}, {"kill_after_s", 2.5}};
    CHECK(caliper_builder::approval_run_text(stop, "") == "Stop the run base at its next checkpoint, and end its process after 2.5 seconds.");
}

TEST_CASE("approval cards: the card of run.start names the interpreter and who chose it") {
    CommandInvocation start;
    start.name = "run.start";
    start.args = json{{"script", "train.py"}};
    const auto text = [&](const caliper_builder::RunInterpreter& interpreter) { return caliper_builder::approval_run_text(start, "", &interpreter); };
    const std::string tail = "The script runs as Python code on this computer.";
    CHECK(text({"/app/python/bin/python", "managed"}).find(tail + " It runs with the Python at "
          "/app/python/bin/python. Caliper chose its managed Python.") != std::string::npos);
    CHECK(text({"/usr/bin/python3", "path"}).find("It runs with the Python at /usr/bin/python3. The PATH lookup "
          "for python3 chose it.") != std::string::npos);
    CHECK(text({"/demo/venv/bin/python", "demo"}).find("It runs with the Python at /demo/venv/bin/python. "
          "The demo environment chose it.") != std::string::npos);
    CHECK(text({"/ws/.venv/bin/python", "workspace"}).find("It runs with the Python at /ws/.venv/bin/python. "
          "The workspace chose it with its .venv folder.") != std::string::npos);
    CHECK(text({"/opt/py/bin/python", "environment"}).find("It runs with the Python at /opt/py/bin/python. The "
          "environment variable CALIPER_RUN_PYTHON chose it.") != std::string::npos);
    CHECK(text({"/opt/py/bin/python", "option"}).find("It runs with the Python at /opt/py/bin/python. "
          "The app option for the run Python chose it.") != std::string::npos);
    CHECK(text({}) == caliper_builder::approval_run_text(start, "") + " No Python interpreter was found.");
}
