// Tests of the control widgets of the blueprint runtime (blueprint_live_host.h,
// design/instruments.md, Control Table): a headless ImGui context with the
// mouse driven through its input queue, a fake run control and a recorder of
// events. A slider bound to param:lr sends the value the person drags to and
// pushes one control event when they let go; a button queues its action or
// pauses the run; a widget without a script or without control sends nothing.
// The suite "gpu" draws a slider row and a button row on the offscreen canvas.
#include "protocol/env_gen.h"
#include "runtime/blueprint_runtime/blueprint_live_host.h"
#include "runtime/blueprint_runtime/blueprint_annotations.h"
#include "runtime/blueprint_runtime/blueprint_offscreen.h"
#include "runtime/blueprint_runtime/blueprint_shortcuts.h"
#include "runtime/blueprint_runtime/component_kit.h"
#include "runtime/interface_engine/ui_imgui_internal.h"

#include <core/session/frame_snapshot.h>
#include <core/session/history.h>
#include <core/session/values.h>
#include <core/blueprint/validate.h>

#include "core/stores/export_service.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_workspace.h"

#include <doctest/doctest.h>

#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;
using caliper_host::BlueprintLiveHost;
using caliper_host::BlueprintLook;
using nlohmann::json;

namespace {

struct FakeRun final : cb::RunControl {
    cb::RunState run;
    cb::Error set_error;
    std::string producer_error;
    std::string session = "first";
    std::vector<std::pair<std::string, json>> sent;
    cb::RunState state() override { return run; }
    cb::Error set_param(const std::string& name, const json& value) override {
        sent.push_back({"set " + name, value});
        if (set_error) return set_error;
        // The live link exposes a successful set until a producer event confirms it.
        for (auto& param : run.params)
            if (param.name == name) param.pending = value;
        producer_error.clear();
        return {};
    }
    std::string param_error(const std::string&) const override { return producer_error; }
    std::string control_session() const override { return session; }
    cb::Error run_action(const std::string& name) override {
        sent.push_back({"run " + name, json()});
        return {};
    }
    cb::Error pause(cb::RunPauseOp op, std::int64_t) override {
        sent.push_back({op == cb::RunPauseOp::pause ? "pause" : "resume", json()});
        return {};
    }
};

struct Recorder final : cb::EventSink {
    std::vector<cb::Event> events;
    std::uint64_t push(cb::Event e) override {
        events.push_back(std::move(e));
        return events.size();
    }
};

cb::RunState training() {
    cb::RunState s;
    s.attached = true;
    s.script = "train.py";
    s.control = true;
    s.state = "running";
    s.step = 3;
    cb::RunParam lr;
    lr.name = "lr";
    lr.type = "number";
    lr.value = 0.01;
    lr.min = 1e-5;
    lr.max = 0.1;
    lr.log = true;
    s.params = {lr};
    cb::RunAction save;
    save.name = "save";
    s.actions = {save};
    return s;
}

blueprint::Control make(const std::string& id, blueprint::ControlKind kind, const std::string& bind) {
    blueprint::Control c;
    c.id = id;
    c.kind = kind;
    c.bind = bind;
    return c;
}

struct Ui {
    ImGuiContext* ctx;
    std::unique_ptr<cb::Session> session;
    std::vector<cb::CommandInvocation> commands;   // what the runtime collects for its host
    void attach(BlueprintLiveHost& host) {
        auto opened = cb::Session::open(blueprint_test::fresh_dir("run-controls"));
        REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
        session = std::move(opened.session);
        session->set_run_control(host.run);
        host.commands = &commands;
        host.events = &session->events();
    }
    std::vector<cb::Event> controls() {
        return session->events().read(0, {{cb::EventKind::control}, {}}, cb::EventRing::kCapacity).events;
    }
    Ui() {
        ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(800, 200);
        io.DeltaTime = 1.0f / 60.0f;
        frame([] {});
    }
    ~Ui() { ImGui::DestroyContext(ctx); }
    void frame(const std::function<void()>& inside) {
        if (session) session->queue().drain(); // The app drains before it draws the next frame.
        ImGui::SetCurrentContext(ctx);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(800, 200));
        ImGui::Begin("controls", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        inside();
        ImGui::End();
        ImGui::Render();
        // The app takes the commands after the draw.
        if (session)
            for (auto& command : std::exchange(commands, {})) session->queue().submit(std::move(command));
    }
    int click(float x, float y, const std::function<bool()>& draw) {
        ImGui::SetCurrentContext(ctx);
        int changes = 0;
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(x, y);
        frame([&] { changes += draw(); });
        io.AddMouseButtonEvent(0, true);
        frame([&] { changes += draw(); });
        io.AddMouseButtonEvent(0, false);
        frame([&] { changes += draw(); });
        frame([&] { changes += draw(); });
        return changes;
    }
};

const ImRect kRow(0, 0, 400, 30);

blueprint::Blueprint instrument_blueprint(std::vector<blueprint::Control> controls) {
    blueprint::Blueprint s;
    s.version = blueprint::kFormatVersion;
    blueprint::StateVar token;
    token.id = "token";
    token.type = blueprint::StateType::integer;
    token.min = 0.0;
    token.max = 63.0;
    s.states = {token};
    s.controls = std::move(controls);
    return s;
}

}  // namespace

TEST_CASE("blueprint controls: a control leaf takes a row of the look's height") {
    blueprint::Control slider = make("lr", blueprint::ControlKind::slider, "param:lr");
    const BlueprintLook look;
    CHECK(caliper_host::blueprint_control_height(slider, look) == 30.0f);
    BlueprintLook big;
    big.text_scale = 2.0f;
    CHECK(caliper_host::blueprint_control_height(slider, big) == 60.0f);
}

TEST_CASE("blueprint controls: a slider bound to param:lr sends the dragged value and pushes one control event") {
    Ui ui;
    FakeRun run;
    run.run = training();
    BlueprintLiveHost host{nullptr, &run};
    ui.attach(host);
    const BlueprintLook look;
    blueprint::Control lr = make("lr", blueprint::ControlKind::slider, "param:lr");
    lr.title = "Learning rate";
    auto draw = [&] { return caliper_host::draw_blueprint_control(lr, kRow, look, host); };
    ui.frame([&] { CHECK_FALSE(draw()); });
    CHECK(run.sent.empty());

    // A click near the right end sets a value near the parameter's maximum.
    CHECK(ui.click(390, 15, draw) >= 1);
    REQUIRE_FALSE(run.sent.empty());
    CHECK(run.sent.back().first == "set lr");
    const double v = run.sent.back().second.get<double>();
    CHECK(v > 0.05);
    CHECK(v <= 0.1);
    const auto events = ui.controls();
    REQUIRE(events.size() == 1);
    const cb::Event& e = events.front();
    CHECK(e.kind == cb::EventKind::control);
    CHECK(e.panel == "lr");
    CHECK(e.origin == "ui");
    CHECK(e.fields == json{{"control", "lr"}, {"bind", "param:lr"}, {"value", v}});
    const auto journal = cb::read_journal(ui.session->workspace() + "/journal/commands.jsonl");
    REQUIRE(journal.events.size() == 1);
    CHECK(journal.events.front().name == "run.set_param");
    CHECK(journal.events.front().args.at("value") == v);

    // The options narrow the range.
    lr.options.max = 0.02;
    ui.click(390, 15, draw);
    REQUIRE_FALSE(run.sent.empty());
    CHECK(run.sent.back().second.get<double>() <= 0.02);
    CHECK(ui.controls().size() == 2); // One request for each click.
}

TEST_CASE("blueprint controls: a slider clamps the script's own range and value to finite numbers it can send") {
    Ui ui;
    FakeRun run;
    run.run = training();
    cb::RunParam& p = run.run.params[0];
    p.type = "integer";
    p.min = -1e300;
    p.max = 1e300;
    p.log = false;
    p.value = 5;
    BlueprintLiveHost host{nullptr, &run};
    ui.attach(host);
    const BlueprintLook look;
    blueprint::Control lr = make("huge", blueprint::ControlKind::slider, "param:lr");
    auto draw = [&] { return caliper_host::draw_blueprint_control(lr, kRow, look, host); };
    ui.frame([&] { draw(); });
    CHECK(ui.click(390, 15, draw) >= 1);
    REQUIRE_FALSE(run.sent.empty());
    REQUIRE(run.sent.back().second.is_number_integer());
    CHECK(run.sent.back().second.get<std::int64_t>() > 0);
    CHECK(run.sent.back().second.get<std::int64_t>() <= 1000000000000000);

    // A value that is not a number, and no range: the slider sends finite numbers.
    p.type = "number";
    p.min.reset();
    p.max.reset();
    p.value = std::numeric_limits<double>::quiet_NaN();
    p.pending = nullptr; // The new producer value replaces the earlier integer edit.
    run.sent.clear();
    lr.id = "nan";
    ui.click(390, 15, draw);
    REQUIRE_FALSE(run.sent.empty());
    CHECK(std::isfinite(run.sent.back().second.get<double>()));
}

TEST_CASE("blueprint controls: a slider without a script, without control or without its parameter sends nothing") {
    Ui ui;
    FakeRun run;
    Recorder rec;
    const BlueprintLook look;
    blueprint::Control lr = make("lr", blueprint::ControlKind::slider, "param:lr");
    BlueprintLiveHost none{&rec, nullptr};
    ui.click(390, 15, [&] { return caliper_host::draw_blueprint_control(lr, kRow, look, none); });
    BlueprintLiveHost host{&rec, &run};
    ui.attach(host);
    ui.click(390, 15, [&] { return caliper_host::draw_blueprint_control(lr, kRow, look, host); });
    run.run = training();
    run.run.control = false;
    ui.click(390, 15, [&] { return caliper_host::draw_blueprint_control(lr, kRow, look, host); });
    run.run.control = true;
    blueprint::Control momentum = make("momentum", blueprint::ControlKind::slider, "param:momentum");
    ui.click(390, 15, [&] { return caliper_host::draw_blueprint_control(momentum, kRow, look, host); });
    CHECK(run.sent.empty());
    CHECK(rec.events.empty());
    CHECK(ui.controls().empty());
}

TEST_CASE("blueprint controls: a slider bound to value holds its value and pushes it") {
    Ui ui;
    Recorder rec;
    BlueprintLiveHost host{&rec, nullptr};
    const BlueprintLook look;
    blueprint::Control w = make("weight", blueprint::ControlKind::slider, "value");
    w.options.min = 0.0;
    w.options.max = 10.0;
    w.options.step = 1.0;
    w.options.value = 2.0;
    auto draw = [&] { return caliper_host::draw_blueprint_control(w, kRow, look, host); };
    ui.click(390, 15, draw);
    REQUIRE(rec.events.size() == 1);
    const double v = rec.events[0].fields["value"].get<double>();
    CHECK(v >= 9.0);
    CHECK(v == std::round(v));
}

TEST_CASE("blueprint controls: a slider bound to a state sends its previews and its committed value as commands") {
    Ui ui;
    blueprint::Control c = make("token_pick", blueprint::ControlKind::slider, "state:token");
    const blueprint::Blueprint bp = instrument_blueprint({c});
    cb::ValueStore values;
    values.reset(bp);
    Recorder rec;
    std::vector<cb::CommandInvocation> commands;
    BlueprintLiveHost host{&rec, nullptr, &values, nullptr, &bp};
    host.commands = &commands;
    const BlueprintLook look;
    const auto draw = [&] { return caliper_host::draw_blueprint_control(c, kRow, look, host); };
    const json before = values.control_value("token_pick");
    CHECK(ui.click(390, 15, draw) >= 1);

    // The draw changed nothing. The commands say what the person did.
    CHECK(values.control_value("token_pick") == before);
    CHECK(rec.events.empty());
    REQUIRE(commands.size() >= 2);
    for (std::size_t i = 0; i < commands.size(); ++i) {
        CHECK(commands[i].name == "control.set");
        CHECK(commands[i].origin == cb::CommandOrigin::ui);
        CHECK(commands[i].args.at("id") == "token_pick");
        CHECK(commands[i].parameter_drag == (i + 1 < commands.size()));
    }
    // The release repeats the last preview although no command was applied yet.
    CHECK(commands.back().args.at("value") == commands[commands.size() - 2].args.at("value"));
    CHECK(commands.back().args.at("value") != before);

    // A host without a session applies them to its own values. One edit gives one event of each kind,
    // and `previous` is the value before the drag.
    for (const auto& command : commands) CHECK(caliper_host::apply_local_control(command, &values, &rec).ok);
    REQUIRE(rec.events.size() == 2);
    CHECK(rec.events[0].kind == cb::EventKind::control);
    CHECK(rec.events[1].kind == cb::EventKind::state);
    CHECK(rec.events[1].fields.at("previous") == before);
    CHECK(values.control_value("token_pick") == commands.back().args.at("value"));

    // Such a host only shows the run, thus it refuses a run command and names the reason.
    cb::CommandInvocation action;
    action.name = "run.action";
    const auto refused = caliper_host::apply_local_control(action, &values, &rec);
    CHECK(refused.error.code == "command.not_available");
    CHECK_FALSE(refused.error.message.empty());
}

TEST_CASE("blueprint controls: a control shows the refusal of its command until a command succeeds") {
    Ui ui;
    FakeRun run;
    run.run = training();
    caliper_host::BlueprintTextures textures;
    caliper_host::BlueprintRuntime rt(textures);
    rt.set_instruments(nullptr, &run);
    auto page = std::make_shared<cb::PageBlueprint>();
    page->resolved = instrument_blueprint({make("save", blueprint::ControlKind::button, "action:save")});
    auto frame = std::make_shared<cb::PageFrame>();
    frame->run_state = run.run;
    frame->run_attachment = run.session;
    rt.set_blueprint(page->resolved);
    rt.set_frame_snapshot(page, frame);
    // The visible button still addresses the first script until the next publication.
    run.session = "second";
    run.run.attached = false;
    const BlueprintLook look;
    std::vector<cb::CommandInvocation> sent;
    const auto draw = [&] {
        rt.draw(ImRect(0, 0, 400, 30), look);
        for (auto& command : rt.take_control_commands()) sent.push_back(std::move(command));
        return false;
    };
    ui.click(200, 15, draw);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].name == "run.action");
    CHECK(sent[0].source_panel == "save");
    CHECK(sent[0].control_attachment == std::optional<std::string>("first"));
    CHECK(rt.take_control_commands().empty());
    CHECK(rt.panel_notice("save").empty());

    const auto generation = rt.blueprint_generation();
    rt.note_command_result("save", "run.action", cb::CommandResult::failure("", cb::Error("run.refused",
        "The script is busy.", "")), generation);
    ui.frame(draw);
    CHECK(rt.panel_notice("save") == "run.action was refused  The script is busy.");
    CHECK(rt.command_refusals().at("save").second.code == "run.refused");
    rt.note_command_result("save", "run.action", cb::CommandResult::success("", json::object()), generation);
    ui.frame(draw);
    CHECK(rt.panel_notice("save").empty());
}

TEST_CASE("blueprint controls: a button queues its action, and run:pause pauses a run and resumes a paused one") {
    Ui ui;
    FakeRun run;
    run.run = training();
    BlueprintLiveHost host{nullptr, &run};
    ui.attach(host);
    const BlueprintLook look;
    blueprint::Control save = make("save", blueprint::ControlKind::button, "action:save");
    save.title = "Save Snapshot";
    CHECK(ui.click(200, 15, [&] { return caliper_host::draw_blueprint_control(save, kRow, look, host); }) == 1);
    REQUIRE(run.sent.size() == 1);
    CHECK(run.sent[0].first == "run save");
    const auto events = ui.controls();
    REQUIRE(events.size() == 1);
    CHECK(events.front().fields == json{{"control", "save"}, {"bind", "action:save"}, {"value", true}});
    const auto journal = cb::read_journal(ui.session->workspace() + "/journal/commands.jsonl");
    REQUIRE(journal.events.size() == 1);
    CHECK(journal.events.front().name == "run.action");
    CHECK(journal.events.front().origin == cb::CommandOrigin::ui);
    CHECK(journal.events.front().args == json{{"name", "save"}});

    blueprint::Control pause = make("pause", blueprint::ControlKind::button, "run:pause");
    auto draw = [&] { return caliper_host::draw_blueprint_control(pause, kRow, look, host); };
    ui.click(200, 15, draw);
    run.run.state = "paused";
    ui.click(200, 15, draw);
    REQUIRE(run.sent.size() == 3);
    CHECK(run.sent[1].first == "pause");
    CHECK(run.sent[2].first == "resume");
    REQUIRE(ui.controls().size() == 3);
    CHECK(ui.controls().back().fields["value"] == "resume");

    // Both controls use the pending requests of the same attachment.
    run.run.actions.front().queued = true;
    run.run.state = "pausing";
    run.run.stop_pending = true;
    ui.click(200, 15, [&] { return caliper_host::draw_blueprint_control(save, kRow, look, host); });
    ui.click(200, 15, draw);
    CHECK(run.sent.size() == 3);
    run.run.stop_pending = false;

    // Before the first step there is nothing to pause; an unknown action is disabled.
    run.run.state = "none";
    run.run.step.reset();
    ui.click(200, 15, draw);
    blueprint::Control eval = make("eval", blueprint::ControlKind::button, "action:evaluate");
    ui.click(200, 15, [&] { return caliper_host::draw_blueprint_control(eval, kRow, look, host); });
    CHECK(run.sent.size() == 3);

    run.run = training();
    run.run.state = "finished";
    ui.click(200, 15, [&] { return caliper_host::draw_blueprint_control(save, kRow, look, host); });
    CHECK(run.sent.size() == 3);
    cb::RunAction checkpoint;
    checkpoint.name = "caliper.checkpoint";
    run.run.actions.push_back(checkpoint);
    blueprint::Control fork = make("checkpoint", blueprint::ControlKind::button, "action:caliper.checkpoint");
    ui.click(200, 15, [&] { return caliper_host::draw_blueprint_control(fork, kRow, look, host); });
    REQUIRE(run.sent.size() == 4);
    CHECK(run.sent.back().first == "run caliper.checkpoint");
}

TEST_CASE("blueprint controls: action buttons show plain labels and their current status") {
    cb::RunState st = training();
    st.actions[0].name = "apply_clamp";
    blueprint::Control clamp = make("clamp", blueprint::ControlKind::button, "action:apply_clamp");
    clamp.title = "Apply Clamp";
    CHECK(caliper_host::blueprint_button_label(clamp, st) == "Apply Clamp");
    st.actions[0].queued = true;
    CHECK(caliper_host::blueprint_button_label(clamp, st) == "Apply Clamp  \xC2\xB7 queued");
    st.actions[0].running = true;
    CHECK(caliper_host::blueprint_button_label(clamp, st) == "Apply Clamp  \xC2\xB7 running");
    st.actions[0].queued = false;
    st.actions[0].running = false;
    CHECK(caliper_host::blueprint_button_label(clamp, st) == "Apply Clamp");
    st.actions.clear();
    CHECK(caliper_host::blueprint_button_label(clamp, st) == "Apply Clamp");
    CHECK(caliper_host::blueprint_button_label(clamp, cb::RunState{}) == "Apply Clamp");
    CHECK(caliper_host::blueprint_button_label(make("save", blueprint::ControlKind::button, "action:save"), cb::RunState{}) ==
          "save");
    blueprint::Control pause = make("pause", blueprint::ControlKind::button, "run:pause");
    CHECK(caliper_host::blueprint_button_label(pause, st) == "Pause");
    st.state = "pausing";
    CHECK(caliper_host::blueprint_button_label(pause, st) == "Stop");
    st.state = "paused";
    CHECK(caliper_host::blueprint_button_label(pause, st) == "Resume");
}

TEST_CASE("blueprint controls: drawn button text excludes binding identifiers") {
    Ui ui;
    FakeRun run;
    run.run = training();
    run.run.actions[0].name = "apply_clamp";
    BlueprintLiveHost host{nullptr, &run};
    const BlueprintLook look;
    blueprint::Control clamp = make("clamp", blueprint::ControlKind::button, "action:apply_clamp");
    clamp.title = "Apply Clamp";
    const auto shown = [&] {
        std::string text;
        ImRect button_rect;
        using GlyphUvRect = std::array<float, 4>;
        std::vector<GlyphUvRect> expected_glyphs;
        ui.frame([&] {
            caliper_host::clear_last_drawn_component_output();
            caliper_host::draw_blueprint_control(clamp, kRow, look, host);
            const auto output = caliper_host::last_drawn_component_output();
            REQUIRE(output.has_value());
            const auto button = std::find_if(output->widgets.begin(), output->widgets.end(), [](const auto& widget) {
                return widget.kind == "button";
            });
            REQUIRE(button != output->widgets.end());
            const char* label = button->label.c_str();
            text.assign(label, ImGui::FindRenderedTextEnd(label));
            const auto& rect = button->rect;
            button_rect = ImRect(rect[0], rect[1], rect[0] + rect[2], rect[1] + rect[3]);
            const auto* control = caliper_host::last_drawn_component_host();
            REQUIRE(control != nullptr);
            const caliper_ui::UiPieceContextScope piece(*control);
            const auto& windows = ImGui::GetCurrentContext()->Windows;
            const auto body = std::find_if(windows.begin(), windows.end(), [](const auto* window) {
                return window->Active && std::string_view(window->Name).find("##ui_piece_body") != std::string_view::npos;
            });
            REQUIRE(body != windows.end());
            ImFontBaked* const font = ImGui::GetDefaultFont()->GetFontBaked((*body)->FontRefSize);
            const char* end = text.data() + text.size();
            for (const char* cursor = text.data(); cursor != end;) {
                unsigned int codepoint = 0;
                cursor += ImTextCharFromUtf8(&codepoint, cursor, end);
                const ImFontGlyph* glyph = font->FindGlyphNoFallback(static_cast<ImWchar>(codepoint));
                REQUIRE(glyph != nullptr);
                if (glyph->Visible)
                    expected_glyphs.push_back({glyph->U0, glyph->V0, glyph->U1, glyph->V1});
            }
        });
        std::vector<GlyphUvRect> control_glyphs;
        std::vector<GlyphUvRect> rendered_glyphs;
        const auto& lists = ImGui::GetDrawData()->CmdLists;
        for (const ImDrawList* list : lists) {
            const bool body = list->_OwnerName &&
                std::string_view(list->_OwnerName).find("##ui_piece_body") != std::string_view::npos;
            for (const ImDrawCmd& command : list->CmdBuffer) {
                const ImDrawVert* vertices = list->VtxBuffer.Data + command.VtxOffset;
                const unsigned int end = command.IdxOffset + command.ElemCount;
                // RenderText submits each glyph as two triangles with an atlas UV rectangle.
                for (unsigned int i = command.IdxOffset; i + 5 < end; i += 3) {
                    const ImDrawIdx* indices = list->IdxBuffer.Data + i;
                    if (indices[0] != indices[3] || indices[2] != indices[4])
                        continue;
                    const auto& top_left = vertices[indices[0]];
                    const auto& top_right = vertices[indices[1]];
                    const auto& bottom_right = vertices[indices[2]];
                    const auto& bottom_left = vertices[indices[5]];
                    if (top_left.uv.x != bottom_left.uv.x || top_right.uv.x != bottom_right.uv.x ||
                        top_left.uv.y != top_right.uv.y || bottom_left.uv.y != bottom_right.uv.y ||
                        top_left.uv.x >= bottom_right.uv.x || top_left.uv.y >= bottom_right.uv.y)
                        continue;
                    const GlyphUvRect glyph{top_left.uv.x, top_left.uv.y, bottom_right.uv.x, bottom_right.uv.y};
                    control_glyphs.push_back(glyph);
                    if (body && button_rect.Contains(top_left.pos) && button_rect.Contains(top_right.pos) &&
                        button_rect.Contains(bottom_right.pos) && button_rect.Contains(bottom_left.pos)) {
                        rendered_glyphs.push_back(glyph);
                    }
                    i += 3;
                }
            }
        }
        REQUIRE_FALSE(expected_glyphs.empty());
        CHECK(rendered_glyphs == expected_glyphs);
        CHECK(control_glyphs == expected_glyphs);
        CHECK(text.find("Apply Clamp") != std::string::npos);
        CHECK(text.find("action:") == std::string::npos);
        CHECK(text.find("apply_clamp") == std::string::npos);
        return text;
    };
    shown();
    run.run.actions[0].queued = true;
    CHECK(shown().find("queued") != std::string::npos);
    run.run.actions[0].running = true;
    CHECK(shown().find("running") != std::string::npos);
    run.run.control = false;
    shown();
    run.run.attached = false;
    CHECK(shown().find("running") == std::string::npos);
    CHECK(run.sent.empty());
}

TEST_CASE("blueprint controls: bound text reads current unplaced script parameter via slider control") {
    FakeRun run;
    run.run = training();
    blueprint::Blueprint instrument;
    instrument.controls.push_back(make("lr_val", blueprint::ControlKind::slider, "param:lr"));
    blueprint::Reference ref;
    ref.kind = blueprint::Reference::Kind::control;
    ref.target = "lr_val";
    ref.fallback = -1.0;
    blueprint::BoundText text;
    text.format = "LR {lr:.3f}";
    text.fields["lr"] = ref;
    BlueprintLiveHost host;
    host.run = &run;
    host.blueprint = &instrument;
    const auto shown = [&] { return caliper_host::blueprint_bound_text_string(text, host); };
    CHECK(shown() == "LR 0.010");
    run.run.params.back().value = 0.025;
    CHECK(shown() == "LR 0.025");
    run.run.params.back().pending = 0.050;
    CHECK(shown() == "LR 0.050");
    run.run.params.back().pending = nullptr;
    run.run.attached = false;
    CHECK(shown() == "LR -1.000");
    run.run.attached = true;
    run.run.params.pop_back();
    CHECK(shown() == "LR -1.000");
    host.run = nullptr;
    CHECK(shown() == "LR -1.000");
    CHECK(run.sent.empty());
}

TEST_CASE("blueprint controls: a pick records its fields in the session and writes the panel's state") {
    blueprint::Blueprint sp = instrument_blueprint({});
    blueprint::Panel world;
    world.id = "world";
    world.primitive = blueprint::Primitive::scene;
    world.options.select = blueprint::StateWrite{"token", "column", std::string("terrain")};
    sp.panels.push_back(world);
    cb::ValueStore values;
    values.reset(sp);
    Recorder rec;
    BlueprintLiveHost host{&rec, nullptr, &values, nullptr, &sp};
    cb::Event pick;
    pick.kind = cb::EventKind::pick;
    pick.panel = "world";
    pick.fields = json{{"entity", "terrain"}, {"fields", {{"entity", "terrain"}, {"row", 3}, {"column", 7}}}};
    caliper_host::record_blueprint_pick("world", pick, host);
    blueprint::Reference token;
    token.target = "token";
    CHECK(values.value(token) == 7);
    REQUIRE(values.last_pick("world"));
    CHECK(values.last_pick("world")->row == std::optional<std::int64_t>(3));
    REQUIRE(rec.events.size() == 1);
    CHECK(rec.events[0].kind == cb::EventKind::state);
    // A pick on another entity writes nothing.
    pick.fields = json{{"entity", "loss"}, {"index", 2}};
    caliper_host::record_blueprint_pick("world", pick, host);
    CHECK(values.value(token) == 7);
}

// ---- drawn on the offscreen canvas (suite "gpu": caliper_blueprint_runtime_gpu) ----------------

TEST_SUITE("gpu") {
TEST_CASE("blueprint controls: a slider row and a button row in the house look") {
    caliper_host::BlueprintOffscreen* c = blueprint_test::canvas();
    if (!c) return;
    FakeRun run;
    run.run = training();
    Recorder rec;
    BlueprintLiveHost host{&rec, &run};
    blueprint::Control lr = make("lr", blueprint::ControlKind::slider, "param:lr");
    lr.title = "Learning rate";
    blueprint::Control save = make("save", blueprint::ControlKind::button, "action:save");
    save.title = "Save checkpoint";
    const BlueprintLook look = c->look();
    const float row = caliper_host::blueprint_control_height(lr, look);
    const int w = 480, h = (int)(2 * row);
    const blueprint_test::Image img = blueprint_test::render(w, h, [&](const ImRect& area) {
        caliper_host::draw_blueprint_control(lr, ImRect(area.Min, ImVec2(area.Max.x, area.Min.y + row)), look, host);
        caliper_host::draw_blueprint_control(save, ImRect(ImVec2(area.Min.x, area.Min.y + row), area.Max), look, host);
    });
    REQUIRE(img.w == w);
    if (const char* dir = std::getenv(caliper_env::kBlueprintTestDump); dir && *dir)
        caliper_host::export_write_png_atomic(std::string(dir) + "/controls-slider-button.png", img.px.data(),
                                              (uint32_t)w, (uint32_t)h);
    // The grab of lr = 0.01 on its log range 1e-5 to 0.1 stands three
    // quarters along the slider, which takes the right part of the row.
    const auto grab = img.count(blueprint_test::near(look.accent, 8), 0, 0, w, (int)row);
    REQUIRE(grab.n > 0);
    CHECK(grab.cx > 0.6 * w);
    // The title and the button's label are drawn: bright text in both rows.
    CHECK(img.count(blueprint_test::bright, 0, 0, w / 3, (int)row).n > 0);
    CHECK(img.count(blueprint_test::bright, 0, (int)row, w, h).n > 0);
    CHECK(run.sent.empty());
}
}  // TEST_SUITE("gpu")

TEST_CASE("blueprint controls: the run buttons are disabled with no run, and with a finished run") {
    FakeRun run;
    cb::RunState live = training();
    // No run control, and a control that is not attached: nothing to act on.
    BlueprintLiveHost none{nullptr, nullptr};
    CHECK(caliper_host::blueprint_run_control_disabled_reason(none, live) == "No script is attached.");
    BlueprintLiveHost host{nullptr, &run};
    cb::RunState detached = live;
    detached.attached = false;
    CHECK(caliper_host::blueprint_run_control_disabled_reason(host, detached) == "No script is attached.");
    // A live run can be acted on, a finished run cannot.
    CHECK(caliper_host::blueprint_run_control_disabled_reason(host, live).empty());
    cb::RunState finished = live;
    finished.state = "finished";
    CHECK(caliper_host::blueprint_run_control_disabled_reason(host, finished) == "The run finished. Start a new run.");
}
