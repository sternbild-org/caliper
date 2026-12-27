// Test fixtures for the runner commands cases on each host.
#pragma once
// Tests of the model runner's commands (runner_commands.h,
// design/hosted-runs.md): run.list, run.start, run.fork, run.stop and run.logs
// over a fake ModelRunner, the checks of the script, the id and the
// parameters, the card that a start and a fork show in every mode with no
// rule, and the argument `run` of the run commands of M1, and the origins that
// may send the side chat's commands. Every result passes its schema
// (open_session checks results).
#include "core/session/tests/helpers.h"

#include <core/commands/journal.h>
#include <core/commands/permissions.h>
#include <core/session/chat_control.h>
#include <core/session/events.h>
#include <core/session/runner_commands.h>
#include <core/session/session.h>

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>

using namespace caliper_builder;
using namespace session_test;
using nlohmann::json;

namespace {

// A run control with a fixed state that records its requests.
struct FakeControl final : RunControl {
    RunState run;
    std::vector<std::string> sent;
    RunState state() override { return run; }
    Error set_param(const std::string& name, const json&) override {
        sent.push_back("set " + name);
        return {};
    }
    Error run_action(const std::string& name) override {
        sent.push_back("run " + name);
        return {};
    }
    Error pause(RunPauseOp, std::int64_t) override {
        sent.push_back("pause");
        return {};
    }
};

// A runner that records each request and answers from a table the test sets.
struct FakeRunner final : ModelRunner {
    std::vector<RunEntry> runs;
    std::vector<RunStartRequest> starts;
    std::vector<RunForkRequest> forks;
    std::vector<std::pair<std::string, double>> stops;
    std::vector<std::pair<std::string, int>> log_calls;
    std::vector<std::string> controls_asked;
    std::vector<std::string> shown;   // the runs that show_run() named
    FakeControl control;   // the control of the run "train-1"
    std::vector<InterventionPoint> points;   // what intervention_points() lists for every run
    std::vector<std::string> points_asked;
    RunInterpreter interp;
    RunInterpreter shipped_interp;   // of a start of the app's own script
    RunInterpreter interpreter(bool shipped) override { return shipped ? shipped_interp : interp; }

    std::vector<RunEntry> list() override { return runs; }
    Error start(const RunStartRequest& r, RunEntry* out) override {
        starts.push_back(r);
        RunEntry e;
        e.id = r.id.empty() ? "train-1" : r.id;
        e.script = r.script;
        e.args = r.args;
        e.params = r.params;
        runs.push_back(e);
        *out = e;
        return {};
    }
    Error fork(const RunForkRequest& r, RunEntry* out) override {
        forks.push_back(r);
        if (r.parent != "train-1") return Error(kRunNotFound, "There is no run " + r.parent + ".");
        RunEntry e;
        e.id = r.id.empty() ? "train-2" : r.id;
        e.script = "train.py";
        e.parent = r.parent;
        e.params = r.params;
        *out = e;
        return {};
    }
    std::vector<InterventionPoint> intervention_points(const std::string& run) override {
        points_asked.push_back(run);
        return points;
    }
    Error stop(const std::string& run, double after, RunEntry* out) override {
        stops.emplace_back(run, after);
        RunEntry e;
        e.id = run;
        e.state = "running";
        e.script = "train.py";
        e.stopping = true;
        e.step = 40;
        *out = e;
        return {};
    }
    Error logs(const std::string& run, int lines, std::vector<std::string>* out) override {
        log_calls.emplace_back(run, lines);
        *out = {"step 1 loss 2.3", "step 2 loss 2.1"};
        return {};
    }
    RunControl* control_of(const std::string& run, Error* error) override {
        controls_asked.push_back(run);
        if (run == "train-1") return &control;
        *error = Error(kRunNotFound, "There is no run " + run + ".");
        return nullptr;
    }
    Error show_run(const std::string& run) override {
        shown.push_back(run);
        return {};
    }
};

// A workspace with scripts/train.py, and a script outside it.
struct Fixture {
    std::string root, ws;
    std::unique_ptr<Session> s;
    FakeRunner runner;

    explicit Fixture(const std::string& name) {
        root = fresh_dir(name);
        ws = root + "/workspace";
        s = open_session(ws);
        std::filesystem::create_directories(ws + "/scripts");
        write_text(ws + "/scripts/train.py", "print('train')\n");
        write_text(root + "/outside.py", "print('outside')\n");
        s->set_model_runner(&runner);
    }
    ~Fixture() { s->set_model_runner(nullptr); }
};

CommandResult send(Session& s, const std::string& name, json args, CommandOrigin origin, const std::string& client) {
    CommandInvocation inv;
    inv.name = name;
    inv.args = std::move(args);
    inv.origin = origin;
    inv.client = client;
    return s.invoke(std::move(inv));
}

// Runs a start or a fork that must wait for its card, approves the card as
// the person, and returns the result.
json approved(Session& s, const std::string& name, json args, CommandOrigin origin = CommandOrigin::ui) {
    const CommandResult r = send(s, name, std::move(args), origin, "");
    INFO(name << " answered " << (r.ok ? r.result().dump() : r.error.code + ": " + r.error.message));
    REQUIRE(r.error.code == "command.needs_approval");
    const CommandResult done = s.registry().approve(r.approval);
    INFO(name << " after approval: " << done.error.code << ": " << done.error.message);
    REQUIRE(done.ok);
    return done.result();
}

// A managed run that runs, as the fake runner lists it.
RunEntry running(const std::string& id) {
    RunEntry e;
    e.id = id;
    e.state = "running";
    e.script = "scripts/train.py";
    return e;
}

}  // namespace
