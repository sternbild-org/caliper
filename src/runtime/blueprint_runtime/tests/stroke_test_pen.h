#pragma once
// The controller of the Stroke Evidence instrument without a drawn panel. A test gives the edits that a pad sends and the
// results that a model returns.
#include "runtime/blueprint_runtime/stroke_evidence.h"
#include "runtime/catalog_providers/live_catalog.h"
#include "compute/live/live_source.h"

#include "runtime/blueprint_runtime/tests/stroke_test_data.h"

#include <core/commands/command.h>
#include <core/session/evaluation_frame.h>
#include <core/session/history.h>
#include <core/session/page_snapshot.h>

#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace stroke_test {

using caliper_host::stroke::Bindings;
using caliper_host::stroke::Controller;
using caliper_host::stroke::Receipt;
using caliper_ui::UiCommandCall;
using caliper_ui::UiFrameInput;
using caliper_ui::UiPanelDrawOutput;

// The controller, its instrument and its history.
struct Pen {
    cb::blueprint::Blueprint bp;
    cb::StepHistory history;
    const Bindings group = Bindings::from(bp).value();
    std::optional<Controller> control{std::in_place, group, history};

    explicit Pen(bool live = false) : Pen(instrument(live)) {}
    explicit Pen(cb::blueprint::Blueprint shown) : bp(std::move(shown)) { history.configure(bp); }

    void begin(int square = 6) { control->begin(nullptr, square, true, false, false, 0); }

    UiFrameInput input(const std::string& panel, bool previous = false, bool viewer = false) {
        UiFrameInput frame;
        frame.panel_id = panel;
        frame.run = history.run();
        frame.cursor.live = history.cursor().live;
        frame.cursor.step = history.cursor().step;
        frame.viewer_only = viewer;
        frame.slot_to_source["eval_result"] = "eval_result";
        if (panel == group.evidence) frame.slot_to_source["eval_reply"] = "eval_reply";
        frame.states = {{"square_size", 6}, {"target_class", -1}};
        control->prepare(frame, previous);
        return frame;
    }

    // The input that a session publishes for this group.
    std::shared_ptr<cb::EvaluationFrame> evaluation_frame(const cb::EvaluationRoute& route) const {
        auto page = std::make_shared<cb::PageFrame>();
        page->run = history.run();
        page->cursor = history.cursor();
        auto frame = std::make_shared<cb::EvaluationFrame>();
        frame->page = std::move(page);
        frame->epoch = history.epoch();
        for (const auto& name : {group.full.catalog, group.scores.catalog}) {
            auto& lane = frame->lanes[name];
            lane.history = cb::AcceptedEvaluations::snapshot(history, name);
            lane.route = route;
        }
        return frame;
    }

    void scrub(int step) {
        auto cursor = history.cursor();
        cursor.live = false;
        cursor.step = step;
        history.set_cursor(cursor);
        begin();
    }

    static auto buffer(float value) {
        std::vector<float> cells(784, value);
        auto data = std::make_shared<std::vector<std::uint8_t>>(784 * sizeof(float));
        std::memcpy(data->data(), cells.data(), data->size());
        return data;
    }

    // Adds a raster to the ink of an edit.
    static void append(UiCommandCall& edit, float value) {
        auto joined = std::make_shared<std::vector<std::uint8_t>>(*edit.buffers.at("raw"));
        const auto more = buffer(value);
        joined->insert(joined->end(), more->begin(), more->end());
        edit.buffers["raw"] = std::move(joined);
    }

    static UiCommandCall request(char name, char parent = 0) {
        UiCommandCall cmd;
        cmd.name = "run.eval";
        cmd.args = {{"shape", {1, 1, 28, 28}}};
        cmd.evaluation_id = id(name);
        cmd.buffers["values"] = buffer(static_cast<float>((parent ? parent : name) - 'a'));
        if (parent) {
            cmd.parent_evaluation = id(parent);
            cmd.args["key"] = "evidence";
            cmd.args["tag"] = 1;
            cmd.args["reply"] = "scores";
            cmd.args["expand"] = {{"occlude", {{"size", 6}, {"stride", 1}, {"fill", 0}}}};
        }
        return cmd;
    }

    static UiCommandCall full_request(const UiFrameInput& frame, char name) {
        auto cmd = request(name);
        cmd.evaluation_run = frame.run;
        cmd.args["reply"] = "full";
        cmd.args["tag"] = 1;
        cmd.args["expand"] = {{"occlude", {{"size", frame.props.at("stroke").at("square")}, {"stride", 1}, {"fill", 0}}}};
        return cmd;
    }

    void edit(char name, float value, const char* action = "ink", int gesture = 1) {
        edit(*control, input(group.pad), name, value, action, gesture);
    }

    static void edit(Controller& pen, const UiFrameInput& frame, char name, float value,
                     const char* action = "ink", int gesture = 1) {
        const auto& stroke = frame.props.at("stroke");
        UiCommandCall local;
        local.name = "stroke.edit";
        local.args = {{"revision", stroke.at("revision").get<int>() + 1}};
        if (pen.bindings.pages) {
            const std::string_view did = action;
            const auto& before = stroke.at("rasters").empty() ? stroke.at("pixels") : stroke.at("rasters")[0];
            auto strokes = json::array();
            local.buffers["raw"] = buffer(value);
            if (did == "ink") {
                strokes.push_back({{"window", ""}, {"gesture", gesture}, {"x", 14}, {"y", 14}});
                append(local, before[0].get<float>());
            }
            local.args.update({{"replaced", did != "ink" && did != "release"}, {"strokes", strokes},
                               {"serial", stroke.at("serial")}});
        } else {
            local.args.update({{"action", action}, {"gesture", gesture}});
            local.buffers["raw"] = buffer(value);
            if (pen.bindings.combined)
                local.buffers["backup"] = buffer(stroke.contains("backup") ?
                    stroke.at("backup")[0].get<float>() : pen.pixels().front());
        }
        UiPanelDrawOutput out;
        out.commands.push_back(local);
        if (frame.cursor.live) {
            out.commands.push_back(pen.bindings.combined ? full_request(frame, name) : request(name));
            out.commands.back().evaluation_run = frame.run;
        } else out.cursor_writes.emplace_back().live = true;
        pen.intake(frame, out, -1);
        CHECK(out.commands.empty());
        CHECK(out.cursor_writes.empty());
    }
};

// The watch of an evaluation whose outcome the test sets.
struct Watch final : cb::EvaluationWatch {
    cb::EvaluationOutcome outcome;
    bool retired = false;
    cb::EvaluationOutcome read() const override { return outcome; }
    void retire() override { retired = true; }
};

// A pen whose first evaluation has a route through the live catalog.
struct RoutedPen : Pen {
    using Signal = caliper_live::EvaluationEvent;
    cb::DataSources sources;
    std::shared_ptr<caliper_host::LiveCatalog> catalog;
    caliper_live::Retention sink;
    const std::string lane = cb::evaluation_lane(bp.evaluation_owner, "", false);
    const std::string name = "eval.own1." + lane;
    cb::CommandInvocation inv;
    Receipt receipt;

    RoutedPen() : Pen(true) {
        history.select_run("run");
        caliper_host::LiveCatalog::Options options;
        options.history = &history;
        catalog = std::make_shared<caliper_host::LiveCatalog>(options);
        REQUIRE(sources.set(cb::CatalogKind::live, catalog));
        catalog->connect_evaluations(sink, history.run());
        sink.evaluation({Signal::Connection, 9, {}, 0, 0, true});
        inv.name = "run.eval";
        inv.source_panel = group.pad;
        inv.evaluation_owner = bp.evaluation_owner;
        inv.evaluation_attachment = "session/9";
        inv.evaluation_run = history.run();
        begin();
        edit('a', .25f);
        control->accept_input(false);
        auto first = control->submit(group.pad);
        REQUIRE(first);
        inv.evaluation_id = first->command.evaluation_id;
        inv.args = first->command.args;
        receipt = first->receipt;
    }

    void poll() { control->begin(&sources, 6, true, false, false, 0); }
    bool needs_input() { return input(group.pad).props.at("stroke").at("request_full") == true; }

    std::shared_ptr<caliper_live::EvaluationControl> issue() {
        auto watch = cb::watch_evaluation(&sources, inv);
        REQUIRE(watch);
        control->admitted(watch);
        auto wire = sink.evaluation_control(name, inv.evaluation_id);
        REQUIRE(wire);
        REQUIRE(wire->issue(9, 42, [] { return true; }));
        return wire;
    }
};

}  // namespace stroke_test
