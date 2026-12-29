// Both script drivers use named controls and wait for the page to accept a press.
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/blueprint_ui_driver.h"
#include "app/builder/open_work.h"
#include "app/pages/instrument_page.h"
#include "blueprint_test_workspace.h"
#include "core/commands/command.h"
#include "core/commands/queue.h"
#include "core/jobs/job_system.h"
#include "core/session/session.h"
#include "runtime/live/live_ui_driver.h"
#include "runtime/ui/control_press.h"
#include "support/builder/page_session.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace caliper_host;
using blueprint_test::HeadlessPageUi;
using blueprint_test::PageSession;
using blueprint_test::write_live_panel;

namespace {

// A page of three buttons, in the hands of both script drivers.
struct PressPage {
    HeadlessPageUi ui;
    AppSession app;
    BlueprintPage page;
    BlueprintUiDriver driver;
    caliper_live::UiDriver live;
    std::vector<caliper_ui::OpenWork> work;

    explicit PressPage(const std::string& script) : driver(script, ""), live(script) {}
    void draw(const std::function<void()>& controls) {
        driver.feed(page);
        driver.begin_draw("landing", app);
        ui.frame([&] { window(controls); });
        driver.set_open_work(work);
        driver.finish_draw(page, app, {});
        driver.feed(page);
    }
    void draw_live(const std::function<void()>& controls) {
        live.feed();
        ui.frame([&] { window(controls); });
        live.finish_draw(nullptr, nullptr, "landing", work);
        live.feed();
    }
    static void window(const std::function<void()>& controls) {
        ImGui::SetNextWindowSize(ImVec2(300, 200));
        ImGui::Begin("Controls");
        controls();
        ImGui::End();
    }
};
bool named_button(const char* name) { return caliper_ui::pressed(name, ImGui::Button(name)); }

}  // namespace

TEST_CASE("press driver: Home fires once on an enabled draw without pointer input") {
    HeadlessPageUi ui;
    PageSession fixture(blueprint_test::fresh_dir("press-home"));
    BlueprintUiDriver driver("press page:home", "");
    int homes = 0;
    const auto draw = [&](bool present, bool enabled) {
        driver.begin_draw("blueprint", fixture.app);
        ui.frame(fixture.app, [&] {
            if (!present) return;
            ImGui::BeginDisabled(!enabled);
            if (fixture.page.draw(fixture.app, "headless", nullptr).home) ++homes;
            ImGui::EndDisabled();
        });
        driver.finish_draw(fixture.page, fixture.app, {});
        driver.feed(fixture.page);
    };
    const auto first = ui.ctx->InputEventsNextEventId;
    SUBCASE("The live driver uses the same control") {
        caliper_live::UiDriver live("press page:home");
        live.feed();
        ui.frame(fixture.app, [&] { if (fixture.page.draw(fixture.app, "headless", nullptr).home) ++homes; });
        live.finish_draw(nullptr, nullptr, "landing", {});
        live.feed();
        REQUIRE_MESSAGE(live.error().empty(), live.error());
        CHECK(live.done());
        CHECK(homes == 1);
        CHECK(ui.ctx->InputEventsNextEventId == first);
        return;
    }
    SUBCASE("One draw without the control does not end the step") {
        draw(false, false);
        CHECK_FALSE(driver.done());
        CHECK(homes == 0);
    }
    SUBCASE("The control becomes enabled in the draw after a disabled one") {
        draw(true, false);
        CHECK_FALSE(driver.done());
        CHECK(homes == 0);
    }
    SUBCASE("An enabled control needs no previous draw") {}
    draw(true, true);
    CHECK(homes == 1);
    CHECK(driver.done());
    CHECK_MESSAGE(driver.error().empty(), driver.error());
    CHECK(ui.ctx->InputEventsNextEventId == first);
    CHECK(ui.ctx->InputEventsQueue.empty());
    draw(true, true);
    CHECK(homes == 1);
}

TEST_CASE("press driver: a page at rest without the control ends the step") {
    PressPage test("press b;page landing");
    std::function<void()> controls;
    std::string why;
    SUBCASE("absent") {
        controls = [] { named_button("a"), named_button("c"); };
        why = "press b: the landing page has no such control, and the app has no open work. It has a, c";
    }
    SUBCASE("absent from a page without controls") {
        controls = [] {};
        why = "press b: the landing page has no such control, and the app has no open work. It has no named control";
    }
    SUBCASE("disabled") {
        controls = [] {
            ImGui::BeginDisabled();
            named_button("b");
            ImGui::EndDisabled();
        };
        why = "press b: the control is disabled, and the app has no open work";
    }
    SUBCASE("disabled by its owner") {
        controls = [] { caliper_ui::pressed("b", ImGui::Button("b"), false); };
        why = "press b: the control is disabled, and the app has no open work";
    }
    SUBCASE("below the visible area") {
        controls = [] {
            ImGui::Dummy(ImVec2(10, 900));
            named_button("b");
        };
        why = "press b: the control is outside the visible area, and the app has no open work";
    }
    SUBCASE("behind a dialog") {
        controls = [] {
            named_button("b");
            if (!ImGui::IsPopupOpen("Question")) ImGui::OpenPopup("Question");
            if (ImGui::BeginPopupModal("Question")) {
                named_button("yes");
                ImGui::EndPopup();
            }
        };
        why = "press b: the control is behind another window, and the app has no open work";
    }
    test.ui.frame([&] { test.window(controls); });   // the dialog opens here, before the step
    while (!test.driver.done()) test.draw(controls);
    CHECK(test.driver.error() == why);
    while (!test.live.done()) test.draw_live(controls);
    CHECK(test.live.error() == why);
}

TEST_CASE("press driver: open work holds the step until the app brings the control") {
    PressPage test("press b");
    const auto without = [] { named_button("a"); };
    int pressed = 0;
    const auto with = [&] { named_button("a"), pressed += named_button("b"); };
    const auto log = [&] { return test.driver.take_log(); };
    using Log = std::vector<std::string>;

    test.work = {{"a command job"}};
    test.draw(without);
    CHECK(log() == Log{"press b: waits for a command job"});
    test.draw(without);
    test.draw(without);
    CHECK(log().empty());   // the log names the work once, not in each draw
    test.work = {{"a command job"}, {"a page change"}};
    test.draw(without);
    CHECK(log() == Log{"press b: waits for a command job, a page change"});
    REQUIRE_FALSE(test.driver.done());

    test.work.clear();
    SUBCASE("the control comes with the draw after the work") {
        test.draw(without);   // the owner of the work publishes its result in the next frame
        REQUIRE_FALSE(test.driver.done());
        test.draw(with);
        CHECK(pressed == 1);
        CHECK(log() == Log{"pressed b"});
        CHECK_MESSAGE(test.driver.error().empty(), test.driver.error());
    }
    SUBCASE("each change of the page starts a new comparison") {
        test.draw(without);
        test.draw([] { named_button("c"); });
        REQUIRE_FALSE(test.driver.done());
        test.draw([] { named_button("c"); });
        CHECK(test.driver.error() ==
              "press b: the landing page has no such control, and the app has no open work. It has c");
    }
    CHECK(test.driver.done());
}

// Another process can bring the target after any number of frames. The script goes on then, and its log says what each
// step waits for.
TEST_CASE("script drivers: a step waits for its target with no limit of frames") {
    using Log = std::vector<std::string>;
    SUBCASE("the blueprint driver") {
        const std::string file = blueprint_test::fresh_dir("driver-wait") + "/ready";
        PressPage test("wait-file " + file + ";page landing");
        const auto draw = [&] { test.draw([] {}); };
        draw();
        CHECK(test.driver.take_log() == Log{"waits: wait-file " + file + ": no file " + file});
        for (int frame = 0; frame < 2000; ++frame) {
            draw();
            REQUIRE_FALSE(test.driver.done());
        }
        CHECK(test.driver.take_log().empty());   // the log says it once, not in each draw
        std::ofstream(file) << "ready";
        while (!test.driver.done()) draw();
        CHECK(test.driver.take_log() == Log{"found ready", "page landing"});
        CHECK_MESSAGE(test.driver.error().empty(), test.driver.error());
    }
    SUBCASE("the live driver") {
        HeadlessPageUi ui;
        bool ready = false;
        caliper_live::UiDriver live("panel world;leave");
        caliper_live::UiDriver::BlueprintHooks hooks;
        hooks.scene_ready = [&](const std::string&) { return ready; };
        live.set_blueprint_hooks(hooks);
        const auto draw = [&] {
            live.finish_draw(nullptr, nullptr, "blueprint", {});
            live.feed();
        };
        draw();
        CHECK(live.take_log() == Log{"waits: panel world: the scene panel 'world' does not draw its scene"});
        for (int frame = 0; frame < 13000; ++frame) {
            draw();
            REQUIRE_FALSE(live.done());
        }
        CHECK(live.take_log().empty());
        ready = true;
        while (!live.done()) draw();
        CHECK(live.take_log() == Log{"panel world draws its scene", "left the window"});
        CHECK_MESSAGE(live.error().empty(), live.error());
    }
}

// A step without its words would wait for nothing that exists.
TEST_CASE("script drivers: a step with a missing or wrong word stops the script before it waits") {
    struct Row {
        const char *step, *error;
    };
    const auto stops = [](auto& driver, const auto& draw, const Row& row) {
        CAPTURE(std::string(row.step));
        draw();
        CHECK(driver.done());
        CHECK(driver.error() == row.error);
        for (const auto& line : driver.take_log()) CHECK(line.rfind("waits: ", 0) != 0);
    };
    for (const Row& row : std::vector<Row>{
             {"click", "click takes <item>"},
             {"wait-file", "wait-file takes <path>"},
             {"tab ready", "tab ready takes <id>"},
             {"tab marks run", "tab marks takes <id> <marks>"},
             {"page home", "page takes landing|blueprint|live|instrument"},
             {"landing section all", "landing section takes projects|demos|instruments|sessions"},
             {"landing", "landing takes selected|status|actions|section|recent|choose <word>"},
             {"save maybe", "save takes until|save|dont-save|cancel"},
             {"until done",
              "until takes idle|prompt|running|preview|applied|declined|handoff|unavailable|conflict|failed"},
             {"patience 30", "patience takes event"}}) {
        PressPage test(row.step);
        stops(test.driver, [&] { test.draw([] {}); }, row);
    }
    for (const Row& row : std::vector<Row>{
             {"click", "click takes <widget>"},
             {"set lr", "set takes <param> <text>"},
             {"pick_panel world 0.5", "pick_panel takes <id> <fx> <fy>"},
             {"pick_panel world 0.5 low", "pick_panel takes <id> <fx> <fy>"},
             {"held nothing", "no event has the kind nothing"}}) {
        PressPage test(row.step);
        caliper_live::UiDriver::BlueprintHooks hooks;
        hooks.scene_ready = [](const std::string&) { return false; };
        hooks.long_poll_held = [](const std::string&) { return std::optional<bool>(); };
        test.live.set_blueprint_hooks(hooks);
        test.live.finish_draw(nullptr, nullptr, "blueprint", {});
        stops(test.live, [&] { test.live.feed(); }, row);
    }
    PressPage test("panel world");
    stops(test.live, [&] { test.live.feed(); }, {"panel world", "panel: the app has no blueprint page"});
}

TEST_CASE("press driver: each kind of open work of the app holds the step") {
    using caliper_host::AppWork;
    const std::filesystem::path ws = blueprint_test::fresh_dir("open-work");
    write_live_panel(ws, "curves");
    PressPage test("press b");
    JobsTray tray;
    const auto without = [] { named_button("a"); };
    const auto holds = [&](const std::vector<caliper_ui::OpenWork>& work, const std::string& name) {
        test.work = work;
        for (int i = 0; i < 3; ++i) {
            test.draw(without);
            CHECK_FALSE(test.driver.done());
        }
        const auto log = test.driver.take_log();
        REQUIRE(log.size() == 1);
        CHECK(log[0] == "press b: waits for " + name);
    };
    SUBCASE("a job, which also opens the tray") {
        JobSystem::JobView job;
        job.label = "instrument.build";
        job.running = true;
        tray.begin_frame({job}, 0);
        holds(caliper_host::open_work(test.app, tray, nullptr, nullptr, {}),
              "the job instrument.build, the layout of the page");
        tray.begin_frame({}, 0);
    }
    SUBCASE("the open of the workspace") {
        AppSession::Options options;
        options.workspace = std::filesystem::canonical(ws).string();
        AppSession::Hooks hooks;
        std::function<void()> open;
        hooks.run_job = [&](const auto&, auto work) { open = std::move(work); return std::string(); };
        test.app.start(options, std::move(hooks));
        test.app.ensure_open();
        holds(caliper_host::open_work(test.app, tray, nullptr, nullptr, {}), "the open of the workspace");
        open();
        test.app.frame();
    }
    SUBCASE("the commands of the session") {
        PageSession fixture(ws);
        const auto work = [&] { return caliper_host::open_work(fixture.app, tray, nullptr, nullptr, {}); };
        fixture.scan([&] { holds(work(), "a command job"); });
        caliper_builder::CommandInvocation read;
        read.name = "blueprint.get";
        auto result = fixture.app.session()->queue().submit(std::move(read));
        holds(work(), "a queued command");
        fixture.answer(result);
        CHECK(work().empty());
    }
    SUBCASE("the command script") {
        const auto script = ws / "script.jsonl";
        // The capture stays in the queue until the test answers it. Thus the script is open work when it sends the
        // command before the queue work of the first frame, and also when it sends the command after that work.
        std::ofstream(script) << R"({"name":"capture.frame","args":{}})" << "\n";
        AppSession::Options options;
        options.workspace = std::filesystem::canonical(ws).string();
        options.script = script.string();
        options.results = (ws / "results.jsonl").string();
        AppSession::Hooks hooks;
        hooks.run_job = [](const std::string&, std::function<void()> work) { work(); return std::string(); };
        hooks.request_capture = [](auto) {};
        test.app.start(options, std::move(hooks));
        test.app.ensure_open();
        test.app.frame();
        test.app.session()->queue().wait_for_work();
        holds(caliper_host::open_work(test.app, tray, nullptr, nullptr, {}), "a queued command, the command script");
        while (test.app.script_running()) {
            test.app.frame();
            test.app.capture_failed("The test has no renderer.");
        }
    }
    SUBCASE("the layout of the blueprint page") {
        PageSession fixture(ws);
        fixture.open("board");
        REQUIRE(fixture.page.request_open(fixture.app, "board"));
        test.ui.frame(fixture.app, [&] { fixture.page.draw(fixture.app, "headless", nullptr); });
        holds(caliper_host::open_work(fixture.app, tray, &fixture.page, nullptr, {}),
              "a queued command, the layout of the page");
        fixture.frames_until([&] { return fixture.page.request_answered(nullptr); });
    }
    SUBCASE("the work that the app itself holds") {
        const std::pair<bool AppWork::*, const char*> kinds[] = {
            {&AppWork::page_change, "a page change"},
            {&AppWork::instrument_open, "the open of an instrument"},
            {&AppWork::project_open, "the open of a project"},
            {&AppWork::stream_open, "the open of a stream"},
            {&AppWork::run_start, "the start of a run"},
            {&AppWork::run_stop, "the stop of a run"},
            {&AppWork::recent_projects, "the list of recent projects"},
            {&AppWork::settings_request, "a request of the agent settings"},
            {&AppWork::setup_action, "a setup action"},
            {&AppWork::demo_python, "the check of the Python of a demo"},
        };
        for (const auto& [fact, name] : kinds) {
            CAPTURE(name);
            AppWork app;
            app.*fact = true;
            holds(caliper_host::open_work(test.app, tray, nullptr, nullptr, app), name);
        }
    }
    // The step ends as soon as the work ends and a draw repeats the page.
    test.work = caliper_host::open_work(test.app, tray, nullptr, nullptr, {});
    CHECK(test.work.empty());
    test.draw(without);
    CHECK_FALSE(test.driver.done());
    test.draw(without);
    CHECK(test.driver.error() ==
          "press b: the landing page has no such control, and the app has no open work. It has a");
}

TEST_CASE("press driver: a cover holds only a control that the page draws") {
    PressPage test("press b");
    test.work = {{"the page cover", true}};
    SUBCASE("drawn") {
        const auto covered = [] { caliper_ui::ControlPress::take("b", false); };
        for (int i = 0; i < 3; ++i) {
            test.draw(covered);
            REQUIRE_FALSE(test.driver.done());
        }
        CHECK(test.driver.take_log() == std::vector<std::string>{"press b: waits for the page cover"});
        test.work.clear();
        test.draw([] { caliper_ui::ControlPress::take("b"); });
        CHECK_MESSAGE(test.driver.error().empty(), test.driver.error());
    }
    SUBCASE("absent") {
        while (!test.driver.done()) test.draw([] { named_button("a"); });
        CHECK(test.driver.error() ==
              "press b: the landing page has no such control, and the app has no open work. It has a");
    }
    CHECK(test.driver.done());
}

TEST_CASE("press driver: a press that closes a text field takes the next draw") {
    PressPage test("press field;type 1;press b");
    int pressed = 0;
    const auto controls = [&] {
        caliper_ui::ControlPress::item("field", "##field", [&](auto id) {
            char text[16] = "loss";
            return ImGui::InputText(id, text, sizeof text);
        });
        pressed += named_button("b");
    };
    while (!test.driver.done()) test.draw(controls);
    CHECK_MESSAGE(test.driver.error().empty(), test.driver.error());
    CHECK(pressed == 1);
    const auto log = test.driver.take_log();
    CHECK(std::count(log.begin(), log.end(), "press b: waits for the input of the script") == 1);
}

TEST_CASE("press driver: a panel holds the step until two of its frames have the same controls") {
    using caliper_ui::ControlPress;
    PressPage test("press ui:pad:Clear");
    // The panel as its worker sees it: a display frame that can start a draw, and the frame that the worker publishes.
    const auto start = [] {
        named_button("a");
        ControlPress::panel_draws("pad", true);
        return ControlPress::panel_request("pad");
    };
    const auto publish = [&](const ControlPress::Controls& controls) {
        test.draw([&] {
            auto draw = start();
            draw.controls = controls;
            ControlPress::acknowledge(std::move(draw));
        });
    };
    const ControlPress::Controls one{{"ui:pad:Draw", ""}}, other{{"ui:pad:Erase", ""}};
    const std::string absent = "press ui:pad:Clear: the landing page has no such control, and the app has no open work. "
                               "It has a, ui:pad:Draw";
    for (int i = 0; i < 3; ++i) {
        test.draw(start);   // the worker is busy with an earlier frame
        REQUIRE_FALSE(test.driver.done());
    }
    CHECK(test.driver.take_log() == std::vector<std::string>{"press ui:pad:Clear: waits for the panel pad"});
    SUBCASE("The frames of the panel agree") {
        for (const auto& controls : {one, other, one}) publish(controls);
        CHECK_FALSE(test.driver.done());
        publish(one);
        CHECK_FALSE(test.driver.done());   // the app page must also repeat its draw
        test.draw(start);
        CHECK(test.driver.error() == absent);
    }
    SUBCASE("A frame from the time before the end of the other work does not count") {
        publish(one);
        ControlPress::PanelDraw early;
        test.work = {{"a command job"}};
        test.draw([&] { early = start(); });
        test.work.clear();
        early.controls = one;
        test.draw([&] { start(), ControlPress::acknowledge(std::move(early)); });
        publish(one);
        test.draw(start);
        CHECK_FALSE(test.driver.done());
        publish(one);
        test.draw(start);
        CHECK(test.driver.error() == absent);
    }
    SUBCASE("The panel brings the control late") {
        publish(one);
        publish(one);
        test.draw([&] {
            auto draw = start();
            draw.taken = true;
            ControlPress::acknowledge(std::move(draw));
        });
        CHECK_MESSAGE(test.driver.error().empty(), test.driver.error());
    }
    SUBCASE("The page cover holds each control of a panel") {
        publish(one);
        publish(one);
        test.work = {{"the page cover", true}};
        for (int i = 0; i < 3; ++i) {
            test.draw([] { named_button("a"); });
            CHECK_FALSE(test.driver.done());
        }
        test.work.clear();
        test.draw([&] {
            auto draw = start();
            draw.taken = true;
            ControlPress::acknowledge(std::move(draw));
        });
        CHECK_MESSAGE(test.driver.error().empty(), test.driver.error());
    }
    SUBCASE("The panel goes out of the visible area") {
        while (!test.driver.done()) test.draw([] { ControlPress::panel_draws("pad", false); });
        CHECK(test.driver.error() ==
              "press ui:pad:Clear: the control is outside the visible area, and the app has no open work");
    }
    SUBCASE("The page has no such panel") {
        while (!test.driver.done()) test.draw([] { named_button("a"); });
        CHECK(test.driver.error() ==
              "press ui:pad:Clear: the landing page has no such control, and the app has no open work. It has a");
    }
    CHECK(test.driver.done());
}
