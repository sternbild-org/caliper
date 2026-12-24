// Test fixtures for the session cases on each host.
#pragma once
// Tests of Session's handlers through the command registry: the catalog and
// data commands, the loader commands with their undo and the path rules for
// each origin, the open blueprint with dry runs, diffs, undo and merging, the
// instrument files and the approval policy, the SessionHost binding, and the
// failure paths of each.
#include "support/builder/format_checks.h"
#include <core/session/session.h>
#include <core/session/history.h>

#include <core/commands/command_table.h>
#include <core/commands/sha256.h>
#include <core/session/blueprint_edit.h>
#include <core/blueprint/format.h>

#include <doctest/doctest.h>

#include <chrono>
#include <mutex>
#include <set>
#include <thread>

#include "protocol/caliper_versions.gen.h"
#include "core/session/tests/helpers.h"


using namespace caliper_builder;
using namespace session_test;
using nlohmann::json;

namespace {

const CommandOrigin kUi = CommandOrigin::ui;
const CommandOrigin kMcp = CommandOrigin::mcp;
const CommandOrigin kAgent = CommandOrigin::agent;
CommandOrigin kApi() { return CommandOrigin::api; }

// A workspace with a CSV file inside it and one outside it.
struct Fixture {
    std::string root;
    std::string ws;
    std::string outside;
    std::unique_ptr<Session> s;

    explicit Fixture(const std::string& name) {
        root = fresh_dir(name);
        ws = root + "/workspace";
        outside = root + "/outside";
        write_text(ws + "/data/metrics.csv", "step,loss\n0,1.0\n1,0.5\n2,0.25\n3,nan\n");
        write_text(outside + "/other.csv", "a,b\n1,2\n3,4\n");
        write_safetensors_f32(ws + "/data/heat.safetensors", "w", {2, 3}, {1, 2, 3, 4, 5, 6});
        s = open_session(ws);
    }

    void reopen(SessionOptions options = {}) {
        s.reset();
        s = open_session(ws, std::move(options));
    }
};

class FakeHost : public SessionHost {
public:
    int renders = 0;
    PanelData last;
    CommandOutput app_info() override {
        return CommandOutput::ok({{"abi_epoch", caliper_versions::kAbiEpoch},
                                  {"host", "0.0.0-test"},
                                  {"libtorch", nullptr},
                                  {"sdk", nullptr},
                                  {"services", json::array()},
                                  {"ui_stack", nullptr},
                                  {"version", "0.0.0-test"}});
    }
    CommandOutput app_instruments() override { return CommandOutput::ok({{"instruments", json::array()}}); }
    CommandOutput app_launch(const std::string& id) override {
        if (id != "com.example.viewer") return CommandOutput::fail(Error("app.instrument_not_found", "No such instrument."));
        return CommandOutput::ok({{"already_open", false}, {"id", id}, {"status", "ACTIVE"}, {"version", "0.1.0"}});
    }
    CommandOutput render_panel(const blueprint::Blueprint&, const PanelData& data, int width, int height) override {
        ++renders;
        last = data;
        return CommandOutput::ok({{"png_base64", "iVBORw0KGgo="}, {"width", width}, {"height", height}});
    }
    CommandOutput capture_frame() override {
        return CommandOutput::fail(Error("capture.unavailable", "The fake host draws no frame."));
    }
};

}  // namespace
