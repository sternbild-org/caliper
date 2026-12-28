// The run bar on a scripted source with real ImGui input: the names of the actions, the scripted driver and the
// text drafts. The frames make draw data only.
#include "../support/scripted_source.h"

#include "runtime/live/live_controls.h"
#include "runtime/live/live_ui_driver.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <string>
#include <utility>
#include <vector>

using namespace live_net_test;
using caliper_net::Json;

namespace {

// ImGui produces CPU draw data only. No window, renderer, or device exists.
struct ControlsUi {
    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGuiContext* context = ImGui::CreateContext();
    ScriptedSource source;
    caliper_live::RunControls controls;
    ControlsUi(std::string value = {}) {
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(1100, 200);
        io.DeltaTime = 1.0f / 60.0f;
        source.controls_now(CALIPER_NET_RUN_RUNNING, 0);
        auto& param = source.ctl.params.front();
        param.name = "prompt"; param.type = CALIPER_NET_PARAM_TEXT; param.value = Json(std::move(value));
        frame();
        frame();
    }
    ~ControlsUi() {
        ImGui::DestroyContext(context);
        ImGui::SetCurrentContext(previous);
    }
    void frame() {
        source.clock_ns += 100 * kMs;
        controls.update(&source, source.clock_ns);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(1100, 200));
        ImGui::Begin("controls", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        caliper_live::draw_run_bar(controls, {}, 1080);
        ImGui::SetCursorPos(ImVec2(10, 100));
        ImGui::Button("Outside");
        ImGui::End();
        ImGui::Render();
    }
    void click(float x, float y) {
        ImGui::GetIO().AddMousePosEvent(x, y); frame();
        ImGui::GetIO().AddMouseButtonEvent(0, true); frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false); frame();
    }
    void focus() {
        const auto widget = caliper_live::bar_widgets().at("param:prompt");
        click((widget.x0 + widget.x1) / 2, (widget.y0 + widget.y1) / 2);
    }
    void enter() {
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true); frame();
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false); frame();
    }
};

}  // namespace

TEST_CASE("live/controls: the two actions of Caliper Py have names for a person") {
    ControlsUi ui;
    ui.source.ctl.actions.resize(3);
    ui.source.ctl.actions[1].name = "caliper.checkpoint";
    ui.source.ctl.actions[2].name = "caliper.stop";
    ++ui.source.ctl.version;
    std::vector<std::string> labels, sent;
    caliper_live::ControlsLook look;
    look.button = [&](const char* label, bool enabled, const char*) {
        labels.push_back(label);
        return enabled && labels.back() == "Stop Run";
    };
    look.submit = [&](const std::string& op, const std::string& name, const Json&, uint32_t, bool) { sent = {op, name}; };
    ui.controls.update(&ui.source, ui.source.clock_ns);
    ImGui::NewFrame();
    ImGui::SetNextWindowSize(ImVec2(1100, 200));
    ImGui::Begin("controls", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
    caliper_live::draw_run_bar(ui.controls, look, 1080);
    ImGui::End();
    ImGui::Render();
    CHECK(labels == std::vector<std::string>{"Pause", "Step", "save", "Save Checkpoint", "Stop Run"});
    CHECK(sent == std::vector<std::string>{CALIPER_NET_OP_RUN, "caliper.stop"});
}

TEST_CASE("live/controls: a script step acts only on an enabled control") {
    ControlsUi ui;
    const std::string refusal = "the server does not let this viewer control (a hub needs --allow-control)";
    ui.source.controls_now(CALIPER_NET_RUN_RUNNING, 0.001);
    auto& flag = ui.source.ctl.params.emplace_back();
    flag.name = "train";
    flag.type = CALIPER_NET_PARAM_BOOLEAN;
    flag.value = Json(false);
    const auto frame = [&](caliper_live::UiDriver& driver) {
        driver.feed();
        ui.frame();
        driver.finish_draw(nullptr, &ui.controls, "live", {});
    };
    const auto play = [&](const std::string& script) {
        caliper_live::UiDriver driver(script);
        while (!driver.done()) frame(driver);
        return std::pair(driver.error(), driver.take_log());
    };
    const std::vector<std::pair<std::string, std::string>> actions = {
        {"click pause", "pause"}, {"toggle train", "param:train"}, {"set lr 0.02", "param:lr"}};

    SUBCASE("A refused step stops the script with the reason") {
        ui.source.access = {false, refusal};
        for (const auto& [step, control] : actions) {
            CAPTURE(step);
            CHECK(play(step).first == "'" + control + "' is disabled: " + refusal);
        }
        CHECK(ui.source.sent.empty());
    }
    SUBCASE("A control that the last input finds disabled fails the step") {
        for (const auto& [step, control] : actions) {
            CAPTURE(step);
            ui.source.access = {true, ""};
            ui.frame();
            caliper_live::UiDriver driver(step);
            // The first frame draws, and the second one aims the pointer.
            frame(driver);
            frame(driver);
            REQUIRE_FALSE(driver.done());
            ui.source.access = {false, refusal};
            while (!driver.done()) frame(driver);
            CHECK(driver.error() == "'" + control + "' is disabled: " + refusal);
        }
        CHECK(ui.source.sent.empty());
    }
    SUBCASE("A step waits until its control is enabled") {
        ui.source.controls_now(CALIPER_NET_RUN_NONE, 0.001);
        caliper_live::UiDriver driver("disabled pause; click pause");
        std::vector<std::string> log;
        while (log.empty()) {
            frame(driver);
            log = driver.take_log();
        }
        CHECK(log == std::vector<std::string>{"'pause' is disabled: the script has called no checkpoint yet"});
        frame(driver);
        CHECK(ui.source.sent.empty());
        ui.source.controls_now(CALIPER_NET_RUN_RUNNING, 0.001);
        while (!driver.done()) frame(driver);
        CHECK_MESSAGE(driver.error().empty(), driver.error());
        REQUIRE(ui.source.sent.size() == 1);
        CHECK(ui.source.sent[0].op == CALIPER_NET_OP_PAUSE);
    }
    SUBCASE("A script checks an expected refusal and goes on") {
        ui.source.access = {false, refusal};
        const auto [error, log] = play("disabled pause; disabled param:train; disabled param:lr; state running");
        CHECK_MESSAGE(error.empty(), error);
        CHECK(log == std::vector<std::string>{"'pause' is disabled: " + refusal, "'param:train' is disabled: " + refusal,
                                              "'param:lr' is disabled: " + refusal, "run state running"});
        CHECK(ui.source.sent.empty());
    }
    SUBCASE("An enabled control fails the check of a refusal") {
        CHECK(play("disabled pause").first == "'pause' is enabled");
        CHECK(play("disabled action:none").first == "'action:none' is not drawn");
    }
}

TEST_CASE("live/controls: the driver sees a pause only after the run bar draws it") {
    ControlsUi ui;
    caliper_live::UiDriver driver("state paused");
    driver.finish_draw(nullptr, &ui.controls, "live", {});
    ui.source.controls_now(CALIPER_NET_RUN_PAUSED, 0);
    ui.controls.update(&ui.source, ui.source.clock_ns);
    REQUIRE(ui.controls.state().run_state == CALIPER_NET_RUN_PAUSED);
    driver.feed();
    CHECK_FALSE(driver.done());
    ui.frame();
    driver.finish_draw(nullptr, &ui.controls, "live", {});
    driver.feed();
    CHECK(driver.done());
    CHECK(driver.error().empty());
}

TEST_CASE("live/controls: text drafts submit once on Return or focus loss") {
    ControlsUi ui;
    ui.focus();
    ImGui::GetIO().AddInputCharactersUTF8("A caf"); ui.frame();
    CHECK(ui.source.sent.empty());
    ImGui::GetIO().AddInputCharactersUTF8("\xc3\xa9"); ui.frame();
    CHECK(ui.source.sent.empty());
    SUBCASE("Return") { ui.enter(); }
    SUBCASE("focus loss") { ui.click(30, 110); }
    REQUIRE(ui.source.sent.size() == 1);
    CHECK(ui.source.sent.front().op == CALIPER_NET_OP_SET);
    CHECK(ui.source.sent.front().name == "prompt");
    CHECK(ui.source.sent.front().value.as_string() == "A caf\xc3\xa9");
    ui.click(30, 110);
    CHECK(ui.source.sent.size() == 1);
}

TEST_CASE("live/controls: text byte caps refuse oversized UTF-8 edits without truncation") {
    std::string prefix(CALIPER_NET_PARAM_TEXT_MAX - 1, 'x');
    std::string suffix = "\xc3\xa9";
    SUBCASE("two byte character") {}
    SUBCASE("three byte character") { prefix.pop_back(); suffix = "\xe2\x82\xac"; }
    ControlsUi ui;
    ui.focus();
    ImGui::GetIO().AddInputCharactersUTF8((prefix + suffix).c_str());
    ui.frame();
    CHECK(ui.source.sent.empty());
    ui.enter();
    CHECK(ui.source.sent.empty());
    CHECK(ui.controls.notice().error);
    CHECK(ui.controls.notice().text.find("draft was retained") != std::string::npos);
    ui.click(30, 110);
    CHECK(ui.source.sent.empty());
    CHECK(ui.source.ctl.params.front().value.as_string().empty());
    ui.focus();
    REQUIRE(ImGui::GetCurrentContext()->InputTextState.TextA.Data);
    CHECK(std::string(ImGui::GetCurrentContext()->InputTextState.TextA.Data) == prefix + suffix);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_End, true); ui.frame();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_End, false); ui.frame();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Backspace, true); ui.frame();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Backspace, false); ui.frame();
    ui.enter();
    REQUIRE(ui.source.sent.size() == 1);
    CHECK(ui.source.sent.back().value.as_string() == prefix);
}

TEST_CASE("live/controls: a session switch discards the active text draft") {
    ControlsUi ui;
    ui.focus();
    ImGui::GetIO().AddInputCharactersUTF8("old draft"); ui.frame();
    REQUIRE(ui.source.sent.empty());
    SUBCASE("session switch with the same controls version") { ui.source.session = "other"; }
    SUBCASE("reset") { ui.controls.reset(); }
    SUBCASE("detach") { ui.controls.update(nullptr, ui.source.clock_ns); }
    ui.source.ctl.params.front().value = Json("new prompt");
    ui.frame();
    ui.enter();
    ui.click(30, 110);
    CHECK(ui.source.sent.empty());
    CHECK(ui.controls.shown_value(ui.controls.state().params.front()).as_string() == "new prompt");
    ui.focus();
    ui.enter();
    CHECK(ui.source.sent.empty());
}

TEST_CASE("live/controls: full text values survive focus and commit unchanged") {
    std::string value;
    for (unsigned i = 0; i < 2048; ++i) value += "\xc3\xa9";
    SUBCASE("UTF-8 byte limit") {}
    SUBCASE("existing multiline value") { value = "first line\nsecond line"; }
    ControlsUi ui(value);
    ui.focus();
    ui.enter();
    ui.click(30, 110);
    CHECK(ui.source.sent.empty());
    CHECK(ui.source.ctl.params.front().value.as_string() == value);
}

TEST_CASE("live/controls: text drafts survive local and producer refusals") {
    ControlsUi ui;
    bool asynchronous = false;
    SUBCASE("local refusal") { ui.source.send_failure = "queue full"; }
    SUBCASE("producer refusal") { asynchronous = true; }
    ui.focus();
    ImGui::GetIO().AddInputCharactersUTF8("A caf\xc3\xa9");
    ui.frame();
    ui.enter();
    if (asynchronous) {
        REQUIRE(ui.source.sent.size() == 1);
        ui.source.reply(1, CALIPER_NET_STATUS_ERROR, {}, CALIPER_NET_ERR_BAD_VALUE);
    }
    ui.click(30, 110);
    CHECK(ui.controls.notice().error);
    CHECK_FALSE(ui.controls.param_error("prompt").empty());
    CHECK_FALSE(ui.controls.param_waiting(ui.controls.state().params.front()));
    ui.source.ctl.params.front().value = Json("A caf\xc3\xa9");
    ++ui.source.ctl.version;
    ui.frame();
    ui.source.ctl.params.front().value = Json("background");
    ++ui.source.ctl.version;
    ui.frame();
    ui.focus();
    REQUIRE(ImGui::GetCurrentContext()->InputTextState.TextA.Data);
    CHECK(std::string(ImGui::GetCurrentContext()->InputTextState.TextA.Data) == "A caf\xc3\xa9");
    ui.source.send_failure.clear();
    ui.enter();
    REQUIRE(ui.source.sent.size() == (asynchronous ? 2 : 1));
    CHECK(ui.source.sent.back().value.as_string() == "A caf\xc3\xa9");
    CHECK(ui.controls.param_error("prompt").empty());
    ui.click(30, 110);
    ui.focus();
    ui.enter();
    CHECK(ui.source.sent.size() == (asynchronous ? 2 : 1));
    ui.click(30, 110);
    ui.source.reply(ui.source.sent.back().id, CALIPER_NET_STATUS_OK, Json("A caf\xc3\xa9"));
    ui.frame();
    ui.source.ctl.params.front().pending = Json("A caf\xc3\xa9");
    ++ui.source.ctl.version;
    ui.frame();
    ui.source.ctl.params.front().pending = {};
    ui.source.ctl.params.front().value = Json("accepted then changed");
    ++ui.source.ctl.version;
    ui.frame();
    ui.focus();
    REQUIRE(ImGui::GetCurrentContext()->InputTextState.TextA.Data);
    CHECK(std::string(ImGui::GetCurrentContext()->InputTextState.TextA.Data) == "accepted then changed");
}

TEST_CASE("live/controls: unnamed sources retain text drafts across frames") {
    ControlsUi ui;
    ui.source.session.clear();
    ui.frame();
    ui.focus();
    ImGui::GetIO().AddInputCharactersUTF8("draft");
    ui.frame();
    ui.frame();
    ui.enter();
    REQUIRE(ui.source.sent.size() == 1);
    CHECK(ui.source.sent.back().value.as_string() == "draft");
}
