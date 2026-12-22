// Test fixtures for the intervene commands cases on each host.
#pragma once
// Tests of the intervention commands (intervene_commands.h,
// design/gpu-programs.md, Intervention Commands): the session binds all four;
// intervene.points and intervene.list give the script's points and
// interventions in the table's form; intervene.set and intervene.clear check
// the request, send it through the run control and say it is pending; the
// refusals carry their codes; and the effect run asks an agent with the rule
// key of the point.
#include "support/builder/format_checks.h"
#include "core/session/tests/helpers.h"

#include <core/commands/command_table.h>
#include <core/commands/journal.h>
#include <core/commands/permissions.h>
#include <core/session/intervene_commands.h>
#include <core/session/session.h>

#include <chrono>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>

#include <doctest/doctest.h>

using namespace caliper_builder;
using namespace session_test;
using nlohmann::json;

namespace {

struct PlainRun final : RunControl {
    RunState state() override { return {}; }
    Error set_param(const std::string&, const nlohmann::json&) override { return {}; }
    Error run_action(const std::string&) override { return {}; }
    Error pause(RunPauseOp, std::int64_t) override { return {}; }
};

// A run control with interventions that records what it sends.
struct FakeRun final : RunControl {
    RunState run;
    bool supported = true;
    std::vector<InterventionPoint> pts;
    std::vector<Intervention> ivs;
    std::vector<Intervention> sets;
    std::vector<std::string> clears;
    Error answer;
    std::vector<json> interpretations;
    std::vector<EvalBinaryPayload> binary_payloads;
    std::map<std::uint32_t, std::string> interpretation_methods;

    RunState state() override { return run; }
    Error set_param(const std::string&, const json&) override { return {}; }
    Error run_action(const std::string&) override { return {}; }
    Error pause(RunPauseOp, std::int64_t) override { return {}; }
    bool interventions_supported() override { return supported; }
    std::vector<InterventionPoint> intervention_points() override { return pts; }
    std::vector<Intervention> interventions() override { return ivs; }
    Error intervene_set(const Intervention& i) override {
        sets.push_back(i);
        return answer;
    }
    Error intervene_clear(const std::string& point) override {
        clears.push_back(point);
        return answer;
    }
    CommandOutput interpret(const std::string& method, const json& params, std::uint32_t request) override {
        if (!request) {
            interpretations.push_back(params);
            request = static_cast<std::uint32_t>(interpretations.size());
            interpretation_methods[request] = method;
        }
        const auto found = interpretation_methods.find(request);
        if (found == interpretation_methods.end() || found->second != method)
            return CommandOutput::fail(Error("interpret.unknown_request", "No matching request is retained."));
        return CommandOutput::ok({{"request_id", request}, {"pending", true}, {"result", nullptr}});
    }
    CommandOutput interpret_with_binary(
        const std::string& method,
        const json& params,
        std::uint32_t request,
        const EvalBinaryPayload& payload) override {
        binary_payloads.push_back(payload);
        return interpret(method, params, request);
    }
};

InterventionPoint point(const std::string& module, std::optional<std::int64_t> head = std::nullopt) {
    InterventionPoint p;
    p.module = module;
    p.type = head ? "Attention" : "Linear";
    if (head) {
        p.point = module + "#" + std::to_string(*head);
        p.kind = "head";
        p.head = head;
    } else {
        p.point = module;
        p.shape = std::vector<std::int64_t>{8, 64, 128};
    }
    return p;
}

FakeRun training() {
    FakeRun f;
    f.run.attached = true;
    f.run.script = "train.py";
    f.run.control = true;
    f.run.state = "running";
    f.run.step = 1200;
    f.pts = {point("blocks.0.attn"), point("blocks.0.attn", 0), point("blocks.0.attn", 1), point("blocks.0.mlp"),
             point("head")};
    Intervention active;
    active.point = "blocks.0.attn#1";
    active.since_step = 1201;
    active.state = "active";
    Intervention ended;
    ended.point = "head";
    ended.from_step = 10;
    ended.until_step = 20;
    ended.since_step = 10;
    ended.state = "ended";
    f.ivs = {active, ended};
    return f;
}

}  // namespace
