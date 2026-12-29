// The page and status bars share the headless frame with the session.
#include "app/alive/alive_host.h"
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/blueprint_ui_driver.h"
#include "app/builder/builder_pane.h"
#include "app/builder/demo_open.h"
#include "app/builder/instrument_actions.h"
#include "app/builder/save_prompt.h"
#include "app/chat/chat_conversation.h"
#include "app/pages/instrument_page.h"
#include "app/pages/host_status_items.h"
#include "app/pages/landing_screen.h"
#include "compute/gfx/recording_backend.h"
#include "blueprint_test_workspace.h"
#include "core/source_gate.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/loading/loading_run.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"
#include "runtime/ui/window_bars.h"
#include "support/attached_run.h"
#include "support/builder/page_session.h"
#include "support/headless_page_ui.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

// BlueprintPage::draw_bars() asks for the items that every page shares (normally from host_status_items.cpp).
std::vector<caliper_ui::StatusItem> host_status_items(const char*) { return {}; }

// The headless target does not draw Landing. The Live script uses its page items.
bool LandingScreen::item_rect(const std::string&, float[4]) const {
    return false;
}

using namespace caliper_host;
using blueprint_test::HeadlessPageUi;
using blueprint_test::PageSession;
using blueprint_test::write_instrument;
using blueprint_test::write_text_panel;
using caliper_test::AttachedRun;
using caliper_test::drawn_words;

TEST_CASE("run status: a source that no run can give keeps its own text in a panel, whatever the run is") {
    HeadlessPageUi ui;
    AttachedRun run;
    caliper::SourceGate gate;
    gate.total = 1;
    gate.unavailable = gate.fault = true;
    gate.missing = "loss";
    const ImRect area(10, 10, 510, 310);
    for (const std::string state : {"running", "paused", "finished", "exited"})
        for (const bool attached : {true, false}) {
            CAPTURE(state);
            CAPTURE(attached);
            run.st.state = state;
            LoadingRun scope(attached ? &run : nullptr, state);
            do ui.frame([&] {
                ImGui::SetNextWindowPos(area.Min);
                ImGui::SetNextWindowSize(area.GetSize());
                ImGui::Begin("panel", nullptr, ImGuiWindowFlags_NoDecoration);
                caliper_ui::draw_ui_loading_state(area.Min, area.Max, gate, caliper_ui::sternbild_ui_look());
                ImGui::End();
            });
            while (ui.new_glyphs);
            CHECK(drawn_words(area) == "SourceUnavailableNodataforthesourceloss.");
        }
}

// The recording backend draws without a GPU. A target larger than its limit fails the draw, and a wait that it does
// not support fails the read after the draw.
TEST_CASE("panel.render: a refusal of an entity scene names the stage that failed") {
    const std::filesystem::path ws = blueprint_test::fresh_dir("entity-scene-stages");
    write_instrument(ws, "board", "Board");
    std::ofstream(ws / "instruments/board/board.blueprint.toml", std::ios::app)
        << "[[source]]\nid = 'points'\ncatalog = 'live:points'\n"
           "[[panel]]\nid = 'world'\nprimitive = 'scene'\n"
           "[[panel.entity]]\npath = 'cloud'\ndraw = 'points'\nbind = { positions = 'points' }\n";
    HeadlessPageUi ui;
    PageSession fixture(ws);
    fixture.open("board");
    fixture.app.set_panel_renderer(BlueprintPage::make_panel_renderer(
        [&] { return fixture.app.session(); },
        [](std::unique_ptr<caliper_gfx::Backend>* owned, caliper_gfx::Backend** gfx,
           const caliper_gfx::ProgramDesc** programs, std::string*) {
            auto caps = caliper_gfx::RecordingBackend::default_caps();
            caps.bits &= ~caliper_gfx::kCapBlockingWait;
            caps.limits.max_texture_dimension_2d = 256;
            auto recording = std::make_unique<caliper_gfx::RecordingBackend>(caps);
            recording->set_auto_complete(false);
            *gfx = recording.get();
            *owned = std::move(recording);
            *programs = nullptr;
            return true;
        }));
    const auto refusal = [&](int width) {
        caliper_builder::CommandInvocation render;
        render.name = "panel.render";
        render.args = {{"id", "world"}, {"width", width}, {"height", 200}};
        auto pending = fixture.app.session()->queue().submit(std::move(render));
        const auto result = fixture.answer(pending);
        CHECK_FALSE(result.ok);
        CHECK(result.error.code == "panel.render_failed");
        return result.error.message;
    };
    const std::string read = refusal(256);
    CHECK_MESSAGE(read.rfind("The scene could not be read back: ", 0) == 0, read);
    const std::string draw = refusal(257);
    CHECK_MESSAGE(draw.rfind("The scene could not be drawn: ", 0) == 0, draw);
}

TEST_CASE("run control: one named control of the page bar starts the first run and a new run") {
    const std::filesystem::path ws = blueprint_test::fresh_dir("run-control");
    write_instrument(ws, "board", "Board");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    fixture.open("board");
    auto& page = fixture.page;
    int runs = 0;
    float rect[4] = {};
    const auto press = [&] {
        BlueprintUiDriver driver("press page:run", "");
        driver.begin_draw("blueprint", fixture.app);
        ui.frame(fixture.app, [&] { page.draw(fixture.app, "headless", nullptr); });
        driver.finish_draw(page, fixture.app, {});
        driver.feed(page);
        CHECK_MESSAGE(driver.error().empty(), driver.error());
        return driver.done();
    };
    CHECK_FALSE(press());   // no run to start: no control
    CHECK_FALSE(page.item_rect("page:run", rect));

    page.set_run_control([&] { ++runs; }, false);
    ui.frame(fixture.app, [&] { page.draw(fixture.app, "headless", nullptr); });
    CHECK(page.item_rect("page:run", rect));
    CHECK(runs == 0);   // the draw starts no run
    CHECK(press());
    CHECK(runs == 1);
    REQUIRE(page.item_rect("page:run", rect));
    const float right = rect[0] + rect[2], run_width = rect[2];

    page.set_run_control([&] { ++runs; }, true);
    CHECK(press());
    CHECK(runs == 2);
    REQUIRE(page.item_rect("page:run", rect));
    CHECK(rect[0] + rect[2] == doctest::Approx(right));   // the same place, with the longer label
    CHECK(rect[2] > run_width);

    page.set_run_control({}, false);
    CHECK_FALSE(press());
    CHECK(runs == 2);
}

TEST_CASE("page bar: it names the page only when no tab does") {
    const std::filesystem::path ws = blueprint_test::fresh_dir("page-title");
    write_instrument(ws, "board", "Board");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    auto& app = fixture.app;
    auto& page = fixture.page;
    InstrumentLoader loader({}, (ws / "data").string());
    loader.set_workspace(app.workspace());
    loader.scan((ws / "instruments").string());
    SavePrompt prompt;
    prompt.instruments.set_catalog(loader, nullptr);
    fixture.open("board");
    float rect[4] = {};
    const auto draw = [&](SavePrompt* tabs) {
        ui.frame(app, [&] { page.draw(app, "headless", nullptr, false, tabs); });
    };

    draw(&prompt);   // the strip lays out a new tab in the next frame
    draw(&prompt);
    CHECK(page.item_rect("selected-tab:board", rect));
    CHECK_FALSE(page.item_rect("page:title", rect));
    draw(nullptr);   // a page with no tab row
    CHECK(page.item_rect("page:title", rect));

    // A new instrument has no tab before its first save.
    REQUIRE(page.request_new(app, "Untitled"));
    fixture.frames_until([&] { return page.request_answered(nullptr); });
    REQUIRE(page.take_new());
    page.enter(app);
    draw(&prompt);
    CHECK(page.item_rect("tab:board", rect));
    CHECK_FALSE(page.item_rect("selected-tab:board", rect));
    CHECK(page.item_rect("page:title", rect));
}

TEST_CASE("status bar: it shows what the agent does") {
    const std::filesystem::path ws = blueprint_test::fresh_dir("agent-item");
    write_instrument(ws, "board", "Board");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    fixture.open("board");
    struct Chat final : ChatReadout {
        ChatHeader head;
        std::vector<ChatItem> list;
        ChatHeader header() const override { return head; }
        const std::vector<ChatItem>& items() const override { return list; }
    } chat;
    caliper_alive::AliveHostFrameInput in;
    in.side_chat = &chat;
    caliper_alive::alive_host().sync(in);
    const auto draw = [&] {
        caliper_alive::alive_host().show(in);
        ui.frame(fixture.app, [&] { fixture.page.draw(fixture.app, "headless", nullptr); });
    };
    float rect[4] = {};
    chat.head.state = "no_agent";
    draw();
    CHECK_FALSE(fixture.page.item_rect("alive:agent-presence", rect));

    chat.head.agent = "Agent";
    chat.head.state = "ready";
    draw();
    REQUIRE(fixture.page.item_rect("alive:agent-presence", rect));
    CHECK(rect[1] >= ImGui::GetIO().DisplaySize.y - sternbild::metric::status_bar);
    caliper_alive::alive_host().reset();
}

TEST_CASE("status bar: it shows the code of a refused builder change in build mode") {
    const std::filesystem::path ws = blueprint_test::fresh_dir("builder-error-item");
    write_text_panel(ws, "note");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    fixture.open("board");
    auto& page = fixture.page;
    float rect[4] = {};
    const auto draw = [&] { ui.frame(fixture.app, [&] { page.draw(fixture.app, "headless", nullptr); }); };
    page.builder()->set_build_mode(true);
    draw();
    CHECK_FALSE(page.item_rect("status:builder-error", rect));

    CHECK_FALSE(page.builder()->remove_panel("absent"));
    draw();
    REQUIRE(page.item_rect("status:builder-error", rect));
    CHECK(rect[1] >= ImGui::GetIO().DisplaySize.y - sternbild::metric::status_bar);
    page.builder()->set_build_mode(false);
    draw();
    CHECK_FALSE(page.item_rect("status:builder-error", rect));
}

TEST_CASE("status bar: a note of the app shows its title, and the tooltip holds the text") {
    const std::filesystem::path ws = blueprint_test::fresh_dir("status-note");
    write_text_panel(ws, "note");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    fixture.open("board");
    float rect[4] = {};
    const auto draw = [&] { ui.frame(fixture.app, [&] { fixture.page.draw(fixture.app, "headless", nullptr); }); };
    draw();
    CHECK_FALSE(fixture.page.item_rect("status:note", rect));

    const std::string title = "Demo Script Changed", note = kDemoScriptChangedNotice;
    fixture.page.set_status_note(note, title);
    draw();
    REQUIRE(fixture.page.item_rect("status:note", rect));
    ImGui::PushFont(sternbild::fonts().ui, sternbild::font_size::ui_small);
    CHECK(rect[2] == doctest::Approx(ImGui::CalcTextSize(title.c_str()).x));
    ImGui::PopFont();

    ImGui::GetIO().AddMousePosEvent(rect[0] + 0.5f * rect[2], rect[1] + 0.5f * rect[3]);
    // ImGui opens a tooltip after the pointer rests for its own delay, which counts the time of the frames.
    const auto tooltip = [] {
        const ImGuiWindow* window = ImGui::FindWindowByName("##Tooltip_00");
        return window && window->Active ? window : nullptr;
    };
    const float delay = ImGui::GetStyle().HoverStationaryDelay + ImGui::GetStyle().HoverDelayShort;
    for (float t = 0.0f; t <= delay; t += ImGui::GetIO().DeltaTime) draw();
    draw();
    REQUIRE(tooltip());
    // The text has more than one line, thus it wraps in the tooltip and the window shows all of it.
    CHECK(tooltip()->Size.x < ImGui::CalcTextSize(note.c_str()).x);
    CHECK(tooltip()->Size.y > 2.0f * ImGui::GetTextLineHeight());

    fixture.page.set_status_note({}, {});
    draw();
    CHECK_FALSE(fixture.page.item_rect("status:note", rect));
}
