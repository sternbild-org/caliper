// The headless page shares its draw with the script driver and the session
// queue. A command result can arrive between a draw and the next input.
#include "blueprint_test_data.h"
#include "blueprint_test_workspace.h"
#include "app/alive/alive_host.h"
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/blueprint_ui_driver.h"
#include "app/builder/builder_pane.h"
#include "app/builder/demo_open.h"
#include "app/builder/open_work.h"
#include "app/builder/save_prompt.h"
#include "app/builder/tests/runs_pane_fake_runner.h"
#include "../../../../tests/support/attached_run.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "app/pages/instrument_page.h"
#include "runtime/live/live_attach.h"
#include "app/pages/page_capture.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/stroke_evidence.h"
#include "runtime/catalog_providers/live_catalog.h"
#include "runtime/interface_engine/ui_clock.h"
#include "app/builder/workspace_events.h"
#include "runtime/live/live_ui_driver.h"
#include "runtime/loading/loading_run.h"
#include "runtime/loading/workspace_loading.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <core/commands/journal.h>
#include <compute/programs/pieces.h>
#include <core/session/history.h>
#include <core/session/session.h>
#include "core/workspace/workspace_files.h"

#include <doctest/doctest.h>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <set>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

// BlueprintPage::draw_bars() asks for the items that every page shares (normally from landing_screen.cpp).
std::vector<caliper_ui::StatusItem> host_status_items(const char*) { return {}; }

// The headless target does not draw Landing. The Live script uses its page items.
bool LandingScreen::item_rect(const std::string&, float[4]) const {
    return false;
}

using namespace caliper_host;
using caliper_test::AttachedRun;

namespace {

struct HeadlessPageUi {
    ImGuiContext* prev = ImGui::GetCurrentContext();
    ImGuiContext* ctx = ImGui::CreateContext();
    bool new_glyphs = false;   // the last frame drew a text for the first time, and the glyph atlas grew

    HeadlessPageUi() {
        ImGui::SetCurrentContext(ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(1440.0f, 900.0f);
        io.DeltaTime = 1.0f / 60.0f;
        sternbild::FontPaths paths = sternbild::default_font_paths();
        paths.display_font.clear();
        REQUIRE(sternbild::load_fonts(paths));
        sternbild::apply_style();
    }
    ~HeadlessPageUi() {
        sternbild::load_fonts_from_memory(nullptr, 0, nullptr, 0);
        ImGui::DestroyContext(ctx);
        ImGui::SetCurrentContext(prev);
    }
    void key(ImGuiKey key, const std::function<void()>& draw, bool command = false) {
        ImGuiIO& io = ImGui::GetIO();
        const auto mod = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
        if (command) io.AddKeyEvent(mod, true);
        io.AddKeyEvent(key, true);
        draw();
        io.AddKeyEvent(key, false);
        if (command) io.AddKeyEvent(mod, false);
        draw();
    }
    void frame(AppSession& app, const std::function<void()>& draw) {
        if (auto* session = app.session()) session->publish_frame();
        frame(draw);
    }
    void frame(const std::function<void()>& draw) {
        ImGui::NewFrame();
        draw();
        ImGui::Render();
        new_glyphs = false;
        for (ImTextureData* tex : ImGui::GetPlatformIO().Textures) {
            if (tex->Status == ImTextureStatus_WantCreate || tex->Status == ImTextureStatus_WantUpdates) {
                new_glyphs = true;
                tex->SetTexID(static_cast<ImTextureID>(static_cast<intptr_t>(1)));
                tex->SetStatus(ImTextureStatus_OK);
            } else if (tex->Status == ImTextureStatus_WantDestroy) {
                tex->SetTexID(ImTextureID_Invalid);
                tex->SetStatus(ImTextureStatus_Destroyed);
            }
        }
    }
};


// This fixture opens the workspace inline. Command jobs use the real worker.
struct PageSession {
    std::ostringstream err;
    AppSession app;
    BlueprintPage page;

    explicit PageSession(const std::filesystem::path& ws,
                         std::shared_ptr<caliper_builder::EventRing> events = {}, AppSession::Hooks hooks = {}) {
        AppSession::Options opts;
        opts.workspace = std::filesystem::canonical(ws).string();
        opts.chosen = true;
        opts.from = "--workspace";
        opts.events = std::move(events);
        hooks.err = &err;
        hooks.run_job = [](const std::string&, std::function<void()> work) {
            work();
            return std::string();
        };
        app.start(opts, hooks);
        app.ensure_open();
        app.frame();
        REQUIRE_MESSAGE(app.session(), app.open_error());
    }
    void finish_jobs() {
        auto& queue = app.session()->queue();
        while (app.has_command_jobs()) {
            queue.wait_for_work();
            app.frame();
        }
    }
    // Runs frames until `done`. A frame ends its queue work at its time budget, thus a slow
    // command can move the answer of the next command to a later frame.
    void frames_until(const std::function<bool()>& done) {
        app.frame();
        while (!done()) {
            app.session()->queue().wait_for_work();
            app.frame();
        }
    }
    caliper_builder::CommandResult answer(std::future<caliper_builder::CommandResult>& result) {
        frames_until([&] { return result.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
        return result.get();
    }
    void finish_list() {
        app.session()->queue().drain();
        finish_jobs();
    }
    void scan(const std::function<void()>& sequence) {
        auto& session = *app.session();
        finish_jobs();
        {
            std::error_code ec;
            caliper_workspace::WorkspaceLock hold(session.workspace(), ec);
            REQUIRE_FALSE(ec);
            caliper_builder::CommandInvocation list;
            list.name = "instrument.list";
            auto result = session.queue().submit(std::move(list));
            session.queue().drain();
            REQUIRE(result.get().ok);
            sequence();
        }
        finish_jobs();
    }
    ~PageSession() {
        app.close();
        page.shutdown();
    }
    void open(const std::string& id) {
        REQUIRE(page.request_open(app, id));
        std::string error;
        frames_until([&] { return page.request_answered(&error); });
        REQUIRE_MESSAGE(error.empty(), error);
        REQUIRE(page.take_open(app));
        page.enter(app);
    }
};

void write_instrument(const std::filesystem::path& ws, const std::string& id, const std::string& title) {
    const auto folder = ws / "instruments" / id;
    std::filesystem::create_directories(folder);
    std::ofstream(folder / (id + ".caliper.toml"))
        << "[instrument]\nid = 'test." << id << "'\nname = '" << title
        << "'\nversion = '1.0.0'\nkind = 'blueprint'\nblueprint = '" << id << ".blueprint.toml'\n";
    std::ofstream(folder / (id + ".blueprint.toml"))
        << "caliper_blueprint = 4\n[instrument]\ntitle = '" << title << "'\n";
}

void write_live_panel(const std::filesystem::path& ws, const std::string& id) {
    write_instrument(ws, "board", "Board");
    std::ofstream(ws / "instruments/board/board.blueprint.toml", std::ios::app)
        << "[[panel]]\nid = '" << id << "'\nprimitive = 'series'\nbind = { y = 'loss' }\n"
           "[[source]]\nid = 'loss'\ncatalog = 'live:loss'\n";
}

void write_text_panel(const std::filesystem::path& ws, const std::string& id) {
    write_instrument(ws, "board", "Board");
    std::ofstream(ws / "instruments/board/board.blueprint.toml", std::ios::app)
        << "[[panel]]\nid = '" << id << "'\nprimitive = 'text'\noptions = { text = 'Note' }\n";
}

}  // namespace

TEST_CASE("blueprint page: a window open records the saved instrument and tells another client") {
    namespace cb = caliper_builder;
    const auto ws = blueprint_test::fresh_dir("window-open");
    write_instrument(ws, "meter", "Meter");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    auto& session = *fixture.app.session();
    cb::CommandInvocation watch;
    watch.name = "events.wait";
    watch.origin = cb::CommandOrigin::api;
    watch.connection = "observer";
    watch.args = {{"cursor", session.events().latest()}, {"session", session.events().session()},
                  {"kinds", {"blueprint"}}, {"follow", true}};
    fixture.open("meter");
    auto read = session.queue().submit(std::move(watch));
    session.queue().drain();  // A frame has a time budget, and it can end before it reaches this command.
    const auto result = read.get();
    REQUIRE_MESSAGE(result.ok, result.error.message);
    const auto& events = result.result().at("events");
    REQUIRE(events.size() == 1);
    CHECK(events.front().at("command") == "instrument.open");
    CHECK(events.front().at("instrument") == "meter");
    CHECK(events.front().at("origin") == "ui");
    const auto journal = cb::read_journal(session.workspace() + "/journal/commands.jsonl");
    REQUIRE(journal.events.size() == 1);
    CHECK(journal.events.front().name == "instrument.open");
    CHECK(journal.events.front().args.at("id") == "meter");
    CHECK(journal.events.front().origin == cb::CommandOrigin::ui);
    CHECK(journal.events.front().ok);
}

TEST_CASE("a second connection captures only the instrument while the tray shows a failed job") {
    namespace cb = caliper_builder;
    const auto ws = blueprint_test::fresh_dir("capture-job");
    write_text_panel(ws, "note");
    HeadlessPageUi ui;
    WorkspaceEvents events;
    events.ring = std::make_shared<cb::EventRing>();
    std::optional<caliper_api::CaptureContent> requested;
    AppSession::Hooks hooks;
    hooks.request_capture = [&](auto content) { requested = content; };
    PageSession fixture(ws, events.ring, std::move(hooks));
    fixture.open("board");
    auto& session = *fixture.app.session();
    cb::CommandInvocation query;
    query.origin = cb::CommandOrigin::api;
    query.connection = "first";
    query.name = "data.query";
    query.args = {{"sql", "SELECT * FROM private_job_marker"}};
    auto receipt = session.queue().submit(std::move(query));
    REQUIRE(fixture.answer(receipt).ok);
    fixture.finish_jobs();
    auto jobs = events.jobs();
    JobsTray tray;
    std::string reason;
    tray.note_failures(jobs, [&](const auto& failure) { reason = failure.reason; });
    REQUIRE(reason.find("private_job_marker") != std::string::npos);
    tray.begin_frame(jobs, 0);
    tray.begin_frame(jobs, JobsTrayPresence::kOpenDelay);
    REQUIRE(tray.open());

    // The approval mark shares the panel's draw list.
    constexpr auto mark = IM_COL32(21, 97, 133, 255);
    ImRect body;
    fixture.page.set_panel_overlay([&](const auto&, const auto&, float x, float y, float w, float h, float header) {
        body = ImRect(x, y + header, x + w, y + h);
        ImGui::GetWindowDrawList()->AddRectFilled({x, y}, {x + w, y + h}, mark);
    });
    ui.frame(fixture.app, [&] { fixture.page.draw(fixture.app, "headless", &tray); });
    cb::CommandInvocation request;
    request.origin = cb::CommandOrigin::mcp;
    request.connection = "second";
    request.name = "capture.frame";
    auto result = session.queue().submit(std::move(request));
    fixture.frames_until([&] { return requested.has_value(); });
    REQUIRE(requested == caliper_api::CaptureContent::page);
    PageCapture capture;
    ui.frame(fixture.app, [&] { fixture.page.draw(fixture.app, "headless", &tray, false, nullptr, false, &capture); });
    const auto* window = ImGui::GetDrawData();
    const auto* page = capture.compose(*window);
    float bounds[4];
    REQUIRE(fixture.page.item_rect("panel:note", bounds));
    auto contains = [](const ImDrawData& data, auto match) {
        for (const auto* list : data.CmdLists)
            for (const auto& cmd : list->CmdBuffer)
                for (unsigned i = 0; i < cmd.ElemCount; ++i)
                    if (match(list->VtxBuffer[cmd.VtxOffset + list->IdxBuffer[cmd.IdxOffset + i]])) return true;
        return false;
    };
    auto approval = [](const ImDrawVert& v) { return v.col == mark; };
    auto below = [&](const ImDrawVert& v) { return v.pos.y > bounds[1] + bounds[3]; };
    CHECK(contains(*window, approval));
    CHECK(contains(*window, below));
    // The Note glyphs come from the text piece. The panel title alone is not the instrument.
    auto note = [&](const ImDrawVert& v) { return body.Contains(v.pos) && v.col == sternbild::col::parchment; };
    REQUIRE(contains(*window, note));
    CHECK(contains(*page, note));
    CHECK_FALSE(contains(*page, approval));
    CHECK_FALSE(contains(*page, below));
    fixture.app.capture_ready(1, 1, {0, 0, 0, 255});
    CHECK(fixture.answer(result).ok);
}

TEST_CASE("a second connection reads why a run failed, and no line of its output") {
    namespace cb = caliper_builder;
    const auto ws = blueprint_test::fresh_dir("capture-failed-run");
    write_live_panel(ws, "loss");
    HeadlessPageUi ui;
    std::optional<caliper_api::CaptureContent> requested;
    AppSession::Hooks hooks;
    hooks.request_capture = [&](auto content) { requested = content; };
    PageSession fixture(ws, {}, std::move(hooks));
    fixture.open("board");
    auto& session = *fixture.app.session();
    runs_panel_test::FakeRunner runner;
    session.set_model_runner(&runner);
    const auto submit = [&](const char* name) {
        cb::CommandInvocation request;
        request.origin = cb::CommandOrigin::mcp;
        request.connection = "second";
        request.name = name;
        return session.queue().submit(std::move(request));
    };
    // The triangles of the window, and those of the capture that the second connection gets.
    struct Picture { std::vector<float> window, content; };
    const auto flat = [](const ImDrawData& data) {
        std::vector<float> out;
        for (const auto* list : data.CmdLists)
            for (const auto& cmd : list->CmdBuffer)
                for (unsigned i = 0; i < cmd.ElemCount; ++i) {
                    const auto& v = list->VtxBuffer[cmd.VtxOffset + list->IdxBuffer[cmd.IdxOffset + i]];
                    out.insert(out.end(), {v.pos.x, v.pos.y, v.uv.x, v.uv.y});
                }
        return out;
    };
    const caliper_live::Attachment attachment;
    const auto draw = [&](const std::string& last_line, int code) {
        cb::RunEntry failed;
        failed.id = "mnist-1";
        failed.state = "failed";
        failed.exit_code = code;
        failed.exit_failure = "The script ended with exit code " + std::to_string(code);
        failed.error = failed.exit_failure + "; run.logs shows its output.";
        failed.last_line = last_line;
        runner.runs = {failed};
        LoadingRun run(session.run_control(), attachment, true, false, "failed", cb::run_failure(failed).app);
        // The run bar of the browser page has no text that only the app window may show.
        session.set_page_run_transition(cb::Session::PageRunTransition::failed, cb::run_failure(failed).shared,
                                        *LoadingRun::readout());
        CHECK(LoadingRun::failure().find(last_line) != std::string::npos);
        const auto published = session.publish_frame();
        REQUIRE(published->page->readout);
        CHECK(published->page->readout->state == "failed");
        CHECK(cb::page_snapshot_json({}, published->page.get(), cb::PageAudience::person).dump().find(last_line) ==
              std::string::npos);
        Picture picture;
        // The first draw of a text can grow the glyph atlas.
        for (int i = 0; i < 2; ++i) {
            PageCapture capture;
            ui.frame(fixture.app, [&] { fixture.page.draw(fixture.app, "headless", nullptr, false, nullptr, false, &capture); });
            picture.window = flat(*ImGui::GetDrawData());
            picture.content = flat(*capture.compose(*ImGui::GetDrawData()));
        }
        return picture;
    };
    // Both lines have the same letters, thus only their order can change the picture.
    draw("private marker", 2);
    const Picture first = draw("private marker", 1), second = draw("marker private", 1), other = draw("private marker", 2);
    REQUIRE_FALSE(first.content.empty());
    CHECK(first.window != second.window);     // the run bar gives the last line
    CHECK(first.content == second.content);
    CHECK(first.content != other.content);    // the panel gives how the script ended

    auto capture = submit("capture.frame");
    fixture.frames_until([&] { return requested.has_value(); });
    CHECK(requested == caliper_api::CaptureContent::page);
    fixture.app.capture_ready(1, 1, {0, 0, 0, 255});
    CHECK(fixture.answer(capture).ok);
    auto listed = submit("run.list");
    const auto list = fixture.answer(listed);
    REQUIRE(list.ok);
    CHECK(list.result().dump().find("exit code 2") != std::string::npos);
    CHECK(list.result().dump().find("private marker") == std::string::npos);
    session.set_model_runner(nullptr);
}

// The letters that the last frame drew in `area`, without the spaces.
std::string drawn_words(const ImRect& area) {
    const auto letter = [](const ImDrawVert& from, const ImDrawVert& to) {
        auto& pool = ImGui::GetIO().Fonts->Builder->BakedPool;
        for (int k = 0; k < pool.Size; ++k)
            for (const auto& glyph : pool[k].Glyphs)
                if (glyph.Visible && glyph.U0 == from.uv.x && glyph.V0 == from.uv.y && glyph.U1 == to.uv.x && glyph.V1 == to.uv.y)
                    return std::string(1, static_cast<char>(glyph.Codepoint));
        return std::string();
    };
    std::string words;
    for (const auto* list : ImGui::GetDrawData()->CmdLists)
        for (const auto& cmd : list->CmdBuffer)
            for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {   // a glyph has two triangles, the first with both corners
                const auto at = [&](unsigned k) { return list->VtxBuffer[cmd.VtxOffset + list->IdxBuffer[cmd.IdxOffset + k]]; };
                if (area.Contains(at(i).pos)) words += letter(at(i), at(i + 2));
            }
    return words;
}

TEST_CASE("run status: a panel without data and panel.data give the text of the run, with or without an attached script") {
    const auto ws = blueprint_test::fresh_dir("detached-run");
    write_live_panel(ws, "loss");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    fixture.open("board");
    auto& session = *fixture.app.session();
    runs_panel_test::FakeRunner runner;
    session.set_model_runner(&runner);
    auto* const detached = session.run_control();   // no script is attached
    AttachedRun attached;
    const caliper_live::Attachment attachment;
    // The words in the panel without their spaces.
    const auto draw = [&] {
        LoadingRun run(session.run_control(), attachment, false, false);
        do ui.frame(fixture.app, [&] { fixture.page.draw(fixture.app, "headless", nullptr); });
        while (ui.new_glyphs);
        float bounds[4];
        REQUIRE(fixture.page.item_rect("panel:loss", bounds));
        const ImRect area(bounds[0], bounds[1], bounds[0] + bounds[2], bounds[1] + bounds[3]);
        return drawn_words(area);
    };
    // The words for the only run of the app's list. No state gives a list without a run.
    const auto panel = [&](const char* state, bool is_attached) {
        caliper_builder::RunEntry entry;
        entry.id = "mnist-1";
        entry.attached = is_attached;
        runner.runs.clear();
        if (state) {
            entry.state = attached.st.state = state;
            runner.runs = {entry};
        }
        session.set_run_control(is_attached ? &attached : detached);
        return draw();
    };
    const auto answer = [&](const std::string& known = {}) {
        caliper_builder::CommandInvocation request;
        request.name = "panel.data";
        request.args = {{"panel", "loss"}, {"known", known}};
        auto pending = session.queue().submit(std::move(request));
        const auto out = fixture.answer(pending);
        REQUIRE(out.ok);
        return out.result();
    };
    // The same words as in the drawn panel, below its title.
    const auto words = [&] {
        const auto gate = answer()["source_gate"];
        std::string out = "loss" + gate["title"].get<std::string>() + gate["detail"].get<std::string>();
        out.erase(std::remove(out.begin(), out.end(), ' '), out.end());
        return out;
    };
    const std::pair<std::string, std::string> texts[] = {
        {"running", "lossWaitingforDataNodataforthesourcelossyet."},
        {"paused", "lossRunPausedResumetherunformoresteps."},
        {"finished", "lossRunFinishedScrubtheretainedsteps,orstartanewrun."},
        {"exited", "lossRunEndedOpenaretainedstep,orstarttherunagain."},
    };
    for (const auto& [state, text] : texts)
        for (const bool is_attached : {true, false}) {
            CAPTURE(state);
            CAPTURE(is_attached);
            CHECK(panel(state.c_str(), is_attached) == text);
            CHECK(words() == text);
        }
    CHECK(panel(nullptr, false) == "lossWaitingforDataRunyourscriptwithPython,andCaliperAppattachestoit.");
    CHECK(words() == "lossWaitingforDataRunyourscriptwithPython,andCaliperAppattachestoit.");
    // A script that ended without a last message keeps its old state, and the list of the app has the end.
    panel("running", true);
    runner.runs[0].state = "exited";
    CHECK(draw() == texts[3].second);
    CHECK(words() == texts[3].second);
    // A pause gives a new answer to a caller that has the last one.
    panel("running", true);
    const std::string version = answer()["version"];
    CHECK(answer(version)["unchanged"] == true);
    panel("paused", true);
    const auto paused = answer(version);
    CHECK(paused["unchanged"] == false);
    CHECK(paused["source_gate"]["title"] == "Run Paused");
    session.set_run_control(detached);
    session.set_model_runner(nullptr);
}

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

TEST_CASE("a page capture keeps the filter of an image and drops the callbacks that can draw") {
    HeadlessPageUi ui;
    const ImDrawCallback nearest = [](const ImDrawList*, const ImDrawCmd*) { FAIL("no renderer"); };
    const ImDrawCallback linear = [](const ImDrawList*, const ImDrawCmd*) { FAIL("no renderer in this test"); };
    const ImDrawCallback draws = [](const ImDrawList*, const ImDrawCmd*) { FAIL("a callback that draws"); };
    ImGui::GetPlatformIO().DrawCallback_SetSamplerNearest = nearest;
    ImGui::GetPlatformIO().DrawCallback_SetSamplerLinear = linear;
    constexpr ImTextureID image = 7;
    PageCapture capture;
    ui.frame([&] {
        auto* dl = ImGui::GetBackgroundDrawList();
        {
            PageCapture::Scope content(&capture);
            dl->AddCallback(nearest, nullptr);
            dl->AddImage(image, {10, 10}, {90, 90});
            dl->AddCallback(linear, nullptr);
            dl->AddCallback(draws, nullptr);
        }
        // This list has no part of the page.
        ImGui::GetForegroundDrawList()->AddCallback(nearest, nullptr);
    });
    const auto* page = capture.compose(*ImGui::GetDrawData());
    REQUIRE(page->CmdLists.Size == 1);
    const auto& commands = page->CmdLists[0]->CmdBuffer;
    REQUIRE(commands.Size == 3);
    CHECK(commands[0].UserCallback == nearest);
    CHECK(commands[1].TexRef.GetTexID() == image);
    CHECK(commands[2].UserCallback == linear);
}

TEST_CASE("a page capture has the tab bar of a floating group with page content and no other group") {
    HeadlessPageUi ui;
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    // Two floating groups of two windows. Only the views belong to the page.
    ImGuiID groups[2] = {};
    const auto window = [&](const char* name, int group) {
        ImGui::SetNextWindowDockID(groups[group]);
        if (ImGui::Begin(name)) ImGui::TextUnformatted(name);
        ImGui::End();
    };
    const auto draw = [&](PageCapture* capture) {
        ui.frame([&] {
            for (int i = 0; i < 2; ++i) {
                if (groups[i]) continue;
                groups[i] = ImGui::DockBuilderAddNode();
                ImGui::DockBuilderSetNodePos(groups[i], ImVec2(100.0f + 600.0f * float(i), 100.0f));
                ImGui::DockBuilderSetNodeSize(groups[i], ImVec2(400.0f, 300.0f));
            }
            {
                PageCapture::Scope content(capture);
                window("view a", 0);
                window("view b", 0);
            }
            window("person a", 1);
            window("person b", 1);
        });
    };
    // The number of drawn points in the tab bar of a group.
    const auto tab_bar = [&](const ImDrawData& data, int group) {
        const auto* node = ImGui::DockBuilderGetNode(groups[group]);
        int points = 0;
        if (!node || !node->TabBar) return points;
        for (const auto* list : data.CmdLists)
            for (const auto& cmd : list->CmdBuffer)
                for (unsigned i = cmd.IdxOffset; i < cmd.IdxOffset + cmd.ElemCount; ++i)
                    points += node->TabBar->BarRect.Contains(list->VtxBuffer[cmd.VtxOffset + list->IdxBuffer[i]].pos);
        return points;
    };
    do draw(nullptr);
    while (!tab_bar(*ImGui::GetDrawData(), 0) || !tab_bar(*ImGui::GetDrawData(), 1));
    PageCapture capture;
    draw(&capture);
    const auto& window_data = *ImGui::GetDrawData();
    const auto& page = *capture.compose(window_data);
    CHECK(tab_bar(page, 0) == tab_bar(window_data, 0));
    CHECK(tab_bar(page, 1) == 0);
}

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

TEST_CASE("run status: the published frame gives how the run of the runner's list failed") {
    const std::filesystem::path ws = blueprint_test::fresh_dir("run-failure");
    write_instrument(ws, "board", "Board");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    fixture.open("board");
    caliper_builder::Session& session = *fixture.app.session();
    runs_panel_test::FakeRunner runner;
    caliper_builder::RunEntry failed;
    failed.id = "mnist-1";
    failed.state = "failed";
    failed.exit_code = 1;
    failed.exit_failure = "The script ended with exit code 1";
    failed.last_line = "ModuleNotFoundError: No module named 'torch'";
    runner.runs = {failed};
    session.set_model_runner(&runner);
    const auto frame = session.publish_frame();
    session.set_model_runner(nullptr);
    REQUIRE(frame);
    REQUIRE(frame->page);
    ProjectLoading load;
    const auto status = load.run_status(frame->page->load_state, false, frame->page->load_reason);
    REQUIRE(status);
    CHECK(status->title == "Run Failed");
    CHECK(status->detail == "The script ended with exit code 1. The output is in runs/mnist-1/output.log.");
    CHECK(load.run_failed());
}

TEST_CASE("pen driver: a step after the capture does not act in a captured frame") {
    HeadlessPageUi ui;
    PageSession fixture(blueprint_test::fresh_dir("pen-off"));
    BlueprintUiDriver driver("pen live;pen off;press page:home", "");
    int captured = 0, homes = 0;
    for (int frame = 0; frame < 9 && !driver.done(); ++frame) {   // three steps of at most three frames
        const bool capture = !driver.pen_phase().empty();   // the app arms the copy before the input
        driver.feed(fixture.page);
        REQUIRE_MESSAGE(driver.error().empty(), driver.error());
        driver.begin_draw("blueprint", fixture.app);
        bool home = false;
        ui.frame([&] { home = fixture.page.draw(fixture.app, "headless", nullptr).home; });
        driver.finish_draw(fixture.page, fixture.app, {});
        CHECK_FALSE((capture && home));
        captured += capture;
        homes += home;
    }
    CHECK(driver.done());
    CHECK(captured > 0);
    CHECK(homes == 1);
}

TEST_CASE("press driver: a refused MNIST launch stops only its own script") {
    using Launch = BlueprintUiDriver::MnistLaunch;
    HeadlessPageUi ui;
    AppSession app;
    BlueprintPage page;
    const auto refuse = [&](Launch action, Launch other, const char* screen, const char* name) {
        BlueprintUiDriver driver(std::string("press ") + name + ";page blueprint", "");
        const auto first = ui.ctx->InputEventsNextEventId;
        bool scripted = false;
        driver.begin_draw(screen, app);
        ui.frame([&] {
            CHECK_FALSE(driver.take_mnist_launch(action));
            REQUIRE(caliper_ui::ControlPress::take(name));
            CHECK_FALSE(driver.take_mnist_launch(other));
            scripted = driver.take_mnist_launch(action);
            CHECK_FALSE(driver.take_mnist_launch(action));
        });
        driver.finish_draw(page, app, {});
        driver.feed(page);
        // The app can refuse the launch after the driver advances to the next step.
        if (scripted) driver.mnist_launch_refused();
        CHECK(driver.error() == "MNIST launch refused");
        CHECK(ui.ctx->InputEventsNextEventId == first);
    };
    SUBCASE("Launch") { refuse(Launch::open, Launch::run, "landing", "demo-launch:mnist"); }
    SUBCASE("Run") { refuse(Launch::run, Launch::open, "blueprint", "page:run"); }
}

TEST_CASE("worker driver: only command jobs in the last draw determine busy") {
    HeadlessPageUi ui;
    PageSession fixture(blueprint_test::fresh_dir("driver-worker"));
    BlueprintUiDriver driver("worker busy;worker idle", "");
    JobsTray tray;
    JobSystem::JobView other;
    other.label = "workspace";
    other.running = true;
    const auto draw = [&] {
        driver.begin_draw("live", fixture.app);
        ui.frame([&] { tray.draw(); });
        driver.finish_draw(fixture.page, fixture.app, tray);
    };
    fixture.scan([&] {
        JobSystem::JobView scan;
        scan.label = "instrument.list";
        scan.running = true;
        tray.begin_frame({scan, other}, 0);
        draw();
    });
    // The drain applied the reply after the last draw, before input.
    REQUIRE_FALSE(fixture.app.has_command_jobs());
    driver.feed(fixture.page);
    REQUIRE(driver.take_log() == std::vector<std::string>{"the worker is busy"});
    tray.begin_frame({other}, JobsTrayPresence::kOpenDelay);
    draw();
    REQUIRE(tray.running_count() == 1);
    driver.feed(fixture.page);
    CHECK(driver.take_log() == std::vector<std::string>{"the worker is idle"});
    CHECK(driver.done());
}

TEST_CASE("press driver: the save publishes the tab before the dialog releases the page") {
    const std::filesystem::path ws = blueprint_test::fresh_dir("driver-save-home");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    auto& app = fixture.app;
    auto& page = fixture.page;
    REQUIRE(page.request_new(app, "Run 42"));
    fixture.frames_until([&] { return page.request_answered(nullptr); });
    REQUIRE(page.take_new());
    page.enter(app);
    InstrumentLoader loader({}, (ws / "data").string());
    loader.set_workspace(app.workspace());
    SavePrompt prompt;
    BlueprintUiDriver driver("tab ready run-42;press page:home", "");
    driver.set_save_prompt(&prompt);
    bool home = false;
    const auto draw = [&] {
        driver.begin_draw("blueprint", app);
        ui.frame(app, [&] {
            home = page.draw(app, "headless", nullptr, false, &prompt).home;
            prompt.instruments.draw(app);
        });
        driver.finish_draw(page, app, {});
    };
    prompt.instruments.save_untitled(app);
    draw();
    app.session()->queue().drain();  // Supply the catalog for the Save button.
    fixture.finish_jobs();
    draw();
    REQUIRE(ImGui::GetTopMostPopupModal());
    ui.key(ImGuiKey_Enter, draw);
    const auto save = app.session()->queue().peek();
    REQUIRE(save);
    REQUIRE(save->invocation.name == "instrument.save");
    CHECK(save->invocation.origin == caliper_builder::CommandOrigin::ui);

    // The save publishes the files before the queue returns its result.
    // Draw in the drain callback while the dialog still awaits the end.
    app.session()->registry().set_history_observer([&](bool) {
        loader.scan((ws / "instruments").string());
        prompt.instruments.set_catalog(loader, nullptr);
        draw();
    });
    app.frame();
    fixture.finish_jobs();
    app.session()->registry().set_history_observer({});
    REQUIRE_FALSE(app.has_command_jobs());
    REQUIRE(ImGui::GetTopMostPopupModal());
    driver.feed(page);
    REQUIRE(driver.take_log() == std::vector<std::string>{"the tab run-42 opens"});
    draw();  // The dialog consumes the result after the page draws.
    CHECK_FALSE(ImGui::GetTopMostPopupModal());
    CHECK_FALSE(ui.ctx->IO.MouseDown[ImGuiMouseButton_Left]);
    // The page was still behind the dialog in that draw.
    driver.feed(page);
    REQUIRE_FALSE(driver.done());
    draw();
    driver.feed(page);
    CHECK(driver.done());
    CHECK_MESSAGE(driver.error().empty(), driver.error());
    CHECK(home);
    CHECK(driver.take_log() == std::vector<std::string>{"pressed page:home"});
}

namespace {

// A dialog of InstrumentActions over the real queue. The worker reads the list of instruments for the dialog, thus a
// held lock of the workspace holds that list.
struct FileDialog {
    std::filesystem::path ws;
    HeadlessPageUi ui;
    PageSession fixture;
    SavePrompt prompt;
    std::function<void()> menu;   // drawn before the dialog, as a page draws its menus

    explicit FileDialog(const std::string& name) : ws(folder(name)), fixture(ws) { new_instrument("Run 42"); }
    static std::filesystem::path folder(const std::string& name) {
        const auto ws = blueprint_test::fresh_dir(name);
        write_instrument(ws, "meter", "Meter");
        write_instrument(ws, "board", "Board");
        return ws;
    }
    AppSession& app() { return fixture.app; }
    void new_instrument(const std::string& title) {
        REQUIRE(fixture.page.request_new(app(), title));
        fixture.frames_until([&] { return fixture.page.request_answered(nullptr); });
        REQUIRE(fixture.page.take_new());
        fixture.page.enter(app());
    }
    void draw() {
        ui.frame(app(), [&] {
            if (menu) menu();
            prompt.instruments.draw(app());
        });
    }
    void key(ImGuiKey key) { ui.key(key, [&] { draw(); }); }
    void type(const char* text) {
        ImGui::GetIO().AddInputCharactersUTF8(text);
        draw();
    }
    // Opens the dialog and runs `sequence` while the worker waits for the list. The next draw has the list.
    void while_list_loads(const std::function<void()>& open, const std::function<void()>& sequence) {
        fixture.finish_jobs();
        {
            std::error_code ec;
            caliper_workspace::WorkspaceLock hold(app().session()->workspace(), ec);
            REQUIRE_FALSE(ec);
            open();
            draw();
            app().session()->queue().drain();
            draw();
            REQUIRE(shown());
            sequence();
            REQUIRE(app().has_command_jobs());
        }
        fixture.finish_jobs();
    }
    bool shown() const { return ImGui::GetTopMostPopupModal(); }
    // The command that the dialog sent and that did not start yet.
    std::string sent() {
        const auto next = app().session()->queue().peek();
        return next ? next->invocation.name : "";
    }
    void finish() {
        fixture.frames_until([&] {
            draw();
            return !shown();
        });
    }
    bool saved(const std::string& id) const {
        return std::filesystem::exists(ws / "instruments" / id / (id + ".blueprint.toml"));
    }
};

}  // namespace

TEST_CASE("file dialog: a Return while the list of instruments loads acts when the list ends") {
    FileDialog dialog("file-dialog-return");
    auto& actions = dialog.prompt.instruments;
    using Action = LandingScreen::FileAction;
    std::function<void()> open;
    const char* text = "";
    std::string command, made, removed;
    SUBCASE("Save") {
        open = [&] { actions.save_untitled(dialog.app()); };
        text = "Named";
        command = "instrument.save";
        made = "named";
    }
    SUBCASE("Save as Copy") {
        dialog.fixture.open("meter");
        open = [&] { actions.save_original(dialog.app(), "meter"); };
        text = "gauge";
        command = "instrument.save";
        made = "gauge";
    }
    SUBCASE("Rename") {
        open = [&] { actions.act(Action::rename, "meter", dialog.prompt); };
        text = "gauge";
        command = "instrument.rename";
        made = "gauge";
        removed = "meter";
    }
    SUBCASE("Duplicate") {
        open = [&] { actions.act(Action::duplicate, "meter", dialog.prompt); };
        text = "Gauge";
        command = "instrument.copy";
        made = "gauge";
    }
    SUBCASE("Remove") {
        open = [&] { actions.act(Action::remove, "meter", dialog.prompt); };
        command = "instrument.remove";
        removed = "meter";
    }
    dialog.while_list_loads(open, [&] {
        if (*text) dialog.type(text);
        dialog.key(ImGuiKey_Enter);
        CHECK(dialog.sent().empty());
    });
    dialog.draw();   // no second key
    REQUIRE(dialog.sent() == command);
    dialog.finish();
    if (!made.empty()) CHECK(dialog.saved(made));
    if (!removed.empty()) CHECK_FALSE(dialog.saved(removed));
}

TEST_CASE("file dialog: Cancel and a replaced document win over a Return that waits for the list") {
    FileDialog dialog("file-dialog-cancel");
    bool answered = false, saved = true;
    const auto escape = [&] { ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true); };
    const auto replace = [&] { dialog.new_instrument("Other"); };
    std::function<void()> while_loading = [] {}, with_list = [] {};
    SUBCASE("Escape before the end of the list") { while_loading = escape; }
    SUBCASE("Escape in the frame that has the list") { with_list = escape; }
    SUBCASE("a replaced document before the end of the list") { while_loading = replace; }
    SUBCASE("a replaced document in the frame that has the list") { with_list = replace; }
    dialog.while_list_loads(
        [&] {
            dialog.prompt.instruments.save_untitled(dialog.app(), [&](bool done) {
                answered = true;
                saved = done;
            });
        },
        [&] {
            dialog.key(ImGuiKey_Enter);
            while_loading();
            dialog.draw();
        });
    with_list();
    dialog.draw();
    CHECK(answered);
    CHECK_FALSE(saved);
    CHECK_FALSE(dialog.shown());
    CHECK(dialog.sent() != "instrument.save");

    // The key does not answer the next dialog.
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
    dialog.prompt.instruments.save_untitled(dialog.app());
    dialog.draw();
    dialog.fixture.finish_list();
    dialog.draw();
    CHECK(dialog.shown());
    CHECK(dialog.sent().empty());
    CHECK_FALSE(dialog.saved("run-42"));
    CHECK_FALSE(dialog.saved("other"));
}

TEST_CASE("file dialog: a Return that waits for the list ends at a refused ID and at a changed ID") {
    FileDialog dialog("file-dialog-refused");
    const auto rename = [&] {
        dialog.prompt.instruments.act(LandingScreen::FileAction::rename, "meter", dialog.prompt);
    };
    SUBCASE("the list has the ID") {
        dialog.while_list_loads(rename, [&] {
            dialog.type("board");
            dialog.key(ImGuiKey_Enter);
        });
        dialog.draw();
        CHECK(dialog.sent().empty());
        dialog.key(ImGuiKey_Enter);   // it goes back to the field
        dialog.type("gauge");
    }
    SUBCASE("the ID changes while the list loads") {
        dialog.while_list_loads(rename, [&] {
            dialog.type("gaug");
            dialog.key(ImGuiKey_Enter);
            dialog.key(ImGuiKey_Enter);   // it goes back to the field
            dialog.type("gauge");
        });
    }
    dialog.draw();
    CHECK(dialog.shown());
    CHECK(dialog.sent().empty());
    dialog.key(ImGuiKey_Enter);
    REQUIRE(dialog.sent() == "instrument.rename");
    dialog.finish();
    CHECK(dialog.saved("gauge"));
}

TEST_CASE("file dialog: the Return that presses Remove in a menu does not answer the dialog") {
    FileDialog dialog("file-dialog-menu");
    SUBCASE("the list loads") {}
    SUBCASE("the list is ready") {
        while (!dialog.prompt.instruments.original(dialog.app(), "meter")) dialog.fixture.finish_list();
    }
    bool open_menu = true;
    dialog.menu = [&] {
        ImGui::Begin("page");
        if (std::exchange(open_menu, false)) ImGui::OpenPopup("menu");
        if (ImGui::BeginPopup("menu")) {
            if (ImGui::MenuItem("Remove"))
                dialog.prompt.instruments.act(caliper_ui::TabAction::remove, "meter", dialog.prompt);
            ImGui::EndPopup();
        }
        ImGui::End();
    };
    dialog.draw();
    dialog.key(ImGuiKey_DownArrow);   // to the first item of the menu
    REQUIRE_FALSE(dialog.shown());
    dialog.key(ImGuiKey_Enter);
    REQUIRE(dialog.shown());
    dialog.fixture.finish_list();
    dialog.draw();
    CHECK(dialog.sent().empty());
    CHECK(dialog.saved("meter"));
}

TEST_CASE("press driver: the jobs tray closes and moves the table during a pending press") {
    // The workspace and table from the side chat failure in #246.
    const std::filesystem::path ws = blueprint_test::fresh_dir("driver-side-chat");
    std::filesystem::create_directories(ws / "data");
    std::ofstream(ws / "data/run42_metrics.csv") << "step,loss,accuracy,lr\n0,2.1,0.1,0.000015\n1,2,0.12,0.00003\n";
    HeadlessPageUi ui;
    ui.ctx->IO.DisplaySize = ImVec2(960, 600);
    PageSession fixture(ws);
    // The frame owns the drain. Subscribe before dispatch, then apply the job reply on that thread.
    const auto run = [&](const std::string& name, nlohmann::json args) {
        caliper_builder::CommandInvocation command;
        command.name = name;
        command.args = std::move(args);
        command.origin = caliper_builder::CommandOrigin::ui;
        auto& queue = fixture.app.session()->queue();
        auto result = queue.submit_following(std::move(command));
        queue.drain();
        fixture.finish_jobs();
        const auto reply = result.get();
        REQUIRE_MESSAGE(reply.ok, name << ": " << reply.error.message);
    };
    run("data.import", {{"paths", {"data/run42_metrics.csv"}}, {"run", true}});
    run("blueprint.new", {{"title", "Run 42"}});
    run("source.add", {{"id", "metrics"}, {"catalog", "table:run42_metrics"}});
    const auto dashboard = blueprint_test::dashboard_fixture();
    for (const auto* id : {"curves", "rows"}) {
        const auto* panel = dashboard.find_panel(id);
        REQUIRE(panel);
        auto args = caliper_builder::panel_command_args(*panel);
        args.erase("options");  // The side chat script uses the default chart and table options.
        if (panel->id == "rows") args["place"] = {{"target", "curves"}, {"where", "below"}};
        run("panel.create", std::move(args));
    }
    run("instrument.save", {{"id", "run42-dashboard"}, {"overwrite", true}});
    fixture.open("run42-dashboard");
    InstrumentLoader loader({}, (ws / "appdata").string());
    loader.set_workspace(fixture.app.workspace());
    loader.scan((ws / "instruments").string());
    SavePrompt prompt;
    prompt.instruments.set_catalog(loader, nullptr);
    BlueprintUiDriver driver("worker idle; press panel:rows", "");
    JobsTray tray;
    JobSystem::JobView job;
    job.label = "instrument.list";
    const auto draw = [&](double now) {
        driver.begin_draw("blueprint", fixture.app);
        job.running = fixture.app.has_command_jobs();
        tray.begin_frame({job}, now);
        ui.frame(fixture.app, [&] { fixture.page.draw(fixture.app, "headless", &tray, false, &prompt); });
        driver.finish_draw(fixture.page, fixture.app, tray);
        driver.feed(fixture.page);
    };
    const auto first = ui.ctx->InputEventsNextEventId;
    fixture.scan([&] {
        draw(0);
        draw(JobsTrayPresence::kOpenDelay);
        REQUIRE(tray.open());
    });
    draw(JobsTrayPresence::kOpenDelay);
    REQUIRE(tray.layout_pending());
    REQUIRE_FALSE(driver.done());
    float before[4], after[4];
    REQUIRE(fixture.page.item_rect("panel:rows", before));
    draw(JobsTrayPresence::kOpenDelay + JobsTrayPresence::kCloseDelay);
    REQUIRE_FALSE(tray.open());
    REQUIRE(fixture.page.item_rect("panel:rows", after));
    CHECK(before[1] + before[3] != after[1] + after[3]);
    CHECK(fixture.page.focused_panel() == "rows");
    CHECK(driver.done());
    CHECK_MESSAGE(driver.error().empty(), driver.error());
    CHECK(ui.ctx->InputEventsNextEventId == first);
}

TEST_CASE("the save prompt offers Cancel as soon as the workspace check must wait") {
    AppSession app;
    AppSession::Options options;
    options.workspace = blueprint_test::fresh_dir("save-wait");
    AppSession::Hooks hooks;
    std::function<void()> open;
    hooks.run_job = [&](const auto&, auto work) { open = std::move(work); return std::string(); };
    app.start(options, std::move(hooks));
    app.ensure_open();

    SavePrompt prompt;
    bool closed = false;
    CHECK(prompt.hold_close(app, [&] { closed = true; }));
    CHECK(prompt.waiting_for_worker());
    prompt.frame(app);
    CHECK(prompt.waiting_for_worker());
    CHECK(prompt.answer("cancel"));
    open();
    app.frame();
    prompt.frame(app);
    CHECK_FALSE(prompt.waiting());
    CHECK_FALSE(closed);
}

TEST_CASE("blueprint page: Home cancels a tab open queued by Don't Save") {
    namespace fs = std::filesystem;
    namespace cb = caliper_builder;
    const fs::path ws = fs::path(CALIPER_BLUEPRINT_TEST_TMP) / "blueprint-page-tab-home";
    std::error_code ec;
    fs::remove_all(ws, ec);
    write_instrument(ws, "meter", "Meter");
    write_instrument(ws, "meter_copy", "Meter Copy");

    HeadlessPageUi ui;
    PageSession fixture(ws);
    auto& app = fixture.app;
    auto& page = fixture.page;
    InstrumentLoader loader({}, (ws / "data").string());
    loader.set_workspace(app.workspace());
    loader.scan((fs::path(app.workspace()) / "instruments").string());
    SavePrompt prompt;
    prompt.instruments.set_catalog(loader, nullptr);
    fixture.open("meter_copy");

    auto& session = *app.session();
    cb::CommandInvocation edit;
    edit.name = "blueprint.set_text";
    edit.args = {{"text", "caliper_blueprint = 4\n[instrument]\ntitle = 'Meter Copy'\ndescription = 'Unsaved'\n"}};
    REQUIRE(session.invoke(std::move(edit)).ok);
    REQUIRE(SavePrompt::state(app) == SavePrompt::Unsaved::yes);

    bool home = false;
    const auto draw = [&] {
        ui.frame(app, [&] {
            prompt.instruments.mark_tabs(app, true, {});
            home = page.draw(app, "headless", nullptr, false, &prompt).home;
            if (!home) page.finish_tab_input(app, prompt);
        });
    };
    draw();
    session.queue().drain();   // complete the catalog reads before selecting a tab
    fixture.finish_jobs();
    draw();
    const auto press = [&](const char* script) {
        BlueprintUiDriver driver(script, "");
        driver.begin_draw("blueprint", app);
        draw();
        driver.finish_draw(page, app, {});
        driver.feed(page);
        REQUIRE(driver.done());
        REQUIRE_MESSAGE(driver.error().empty(), driver.error());
    };
    press("press tab:meter");
    prompt.frame(app);
    REQUIRE(prompt.is_open());
    REQUIRE(prompt.answer("dont-save"));
    prompt.frame(app);

    const auto queued = session.queue().peek();
    REQUIRE(queued);
    CHECK(queued->invocation.name == "instrument.open");
    CHECK(queued->invocation.args.at("id") == "meter");
    std::string error;
    CHECK_FALSE(page.request_answered(&error));

    press("press page:home");
    REQUIRE(home);
    page.leave();
    app.frame();   // release the tab open only after Home
    REQUIRE(page.request_answered(&error));
    CHECK(error.empty());
    CHECK_FALSE(page.take_open(app));

    page.enter(app);   // reopen the project from Home
    draw();
    CHECK(page.instrument_id() == "meter_copy");
    CHECK(prompt.instruments.tabs.marks("meter_copy") == "unsaved");
}

TEST_CASE("blueprint page: a tab press of the browser asks as the app window does, and only its own question takes the answer") {
    namespace fs = std::filesystem;
    namespace cb = caliper_builder;
    using cb::SaveAnswer;
    using Shown = cb::SaveQuestion::State;
    const fs::path ws = blueprint_test::fresh_dir("blueprint-page-tab-browser");
    write_instrument(ws, "meter", "Meter");
    write_instrument(ws, "meter-copy", "Meter Copy");

    HeadlessPageUi ui;
    SavePrompt prompt;
    BlueprintPage* shown_page = nullptr;
    AppSession* shown_app = nullptr;
    AppSession::Hooks hooks;
    hooks.open_tab = [&](const std::string& id) { return shown_page->open_tab(*shown_app, prompt, id); };
    hooks.decide_save = [&](const std::string& question, SaveAnswer answer) { return prompt.answer(question, answer); };
    PageSession fixture(ws, {}, hooks);
    auto& app = fixture.app;
    auto& page = fixture.page;
    shown_page = &page;
    shown_app = &app;
    InstrumentLoader loader({}, (ws / "data").string());
    loader.set_workspace(app.workspace());
    loader.scan((fs::path(app.workspace()) / "instruments").string());
    prompt.instruments.set_catalog(loader, nullptr);
    fixture.open("meter-copy");
    auto& session = *app.session();
    const auto draw = [&] {
        ui.frame(app, [&] {
            cb::PageProject project;
            project.tabs_busy = page.tabs_busy(prompt);
            project.save = prompt.question();
            prompt.instruments.mark_tabs(app, true, std::move(project));
            page.draw(app, "headless", nullptr, false, &prompt);
        });
    };
    draw();
    fixture.finish_jobs();
    draw();
    const auto send = [&](const char* name, nlohmann::json args, cb::CommandOrigin origin = cb::CommandOrigin::ui) {
        cb::CommandInvocation inv;
        inv.name = name;
        inv.args = std::move(args);
        inv.origin = origin;
        inv.client = "browser";
        inv.connection = "browser-session";
        auto reply = session.queue().submit(std::move(inv));
        return fixture.answer(reply);
    };
    const auto press = [&](const char* id) { return send("app.open_tab", {{"id", id}}); };
    const auto decide = [&](const std::string& question, const char* decision) {
        return send("app.decide_save", {{"question", question}, {"decision", decision}});
    };
    const auto project = [&] {
        draw();
        session.publish_frame();
        const auto request = send("page.snapshot", nlohmann::json::object());
        const auto snapshot = cb::page_snapshot_from_json(cb::command_result_value(request));
        REQUIRE_MESSAGE(snapshot.ok(), snapshot.why);
        REQUIRE(snapshot.snapshot.project);
        return *snapshot.snapshot.project;
    };
    // The question waits for the list of the saved instruments, which a job reads.
    const auto wait_for_question = [&] {
        while (!prompt.is_open()) {
            prompt.frame(app);
            app.frame();
            fixture.finish_jobs();
        }
    };
    CHECK_FALSE(project().tabs_busy);
    CHECK(press("nothing").error.code == "instrument.not_found");

    cb::CommandInvocation edit;
    edit.name = "blueprint.set_text";
    edit.args = {{"text", "caliper_blueprint = 4\n[instrument]\ntitle = 'Meter Copy'\ndescription = 'Unsaved'\n"}};
    REQUIRE(session.invoke(std::move(edit)).ok);

    // The tab of the open instrument keeps its changes and asks nothing.
    const auto kept = press("meter-copy");
    REQUIRE_MESSAGE(kept.ok, kept.error.message);
    prompt.frame(app);
    CHECK_FALSE(prompt.waiting());
    CHECK(SavePrompt::state(app) == SavePrompt::Unsaved::yes);

    // No agent presses a tab, and none decides about the changes of the person.
    REQUIRE(press("meter").ok);
    wait_for_question();
    const auto asked = project();
    CHECK(asked.tabs_busy);
    REQUIRE(asked.save);
    CHECK(asked.save->state == Shown::asking);
    CHECK(asked.save->name == "Meter Copy");
    for (const auto origin : {cb::CommandOrigin::agent, cb::CommandOrigin::mcp, cb::CommandOrigin::api, cb::CommandOrigin::viewer}) {
        CHECK(send("app.open_tab", {{"id", "meter"}}, origin).error.code == "command.not_allowed");
        CHECK(send("app.decide_save", {{"question", asked.save->id}, {"decision", "dont_save"}}, origin).error.code == "command.not_allowed");
    }
    CHECK(press("meter").error.code == "command.busy");
    CHECK(decide("another", "dont_save").error.code == "command.not_available");
    prompt.frame(app);
    REQUIRE(project().save);
    CHECK(project().save->id == asked.save->id);

    REQUIRE(decide(asked.save->id, "cancel").ok);
    prompt.frame(app);
    CHECK_FALSE(project().save);
    CHECK_FALSE(project().tabs_busy);
    CHECK(page.instrument_id() == "meter-copy");
    CHECK(SavePrompt::state(app) == SavePrompt::Unsaved::yes);

    // An answer to the question before changes nothing, and Save saves before the next instrument opens.
    REQUIRE(press("meter").ok);
    wait_for_question();
    const auto again = project();
    REQUIRE(again.save);
    CHECK(again.save->id != asked.save->id);
    CHECK(decide(asked.save->id, "dont_save").error.code == "command.not_available");
    REQUIRE(decide(again.save->id, "save").ok);
    CHECK(decide(again.save->id, "dont_save").error.code == "command.not_available");
    while (prompt.waiting()) {
        prompt.frame(app);
        app.frame();
    }
    fixture.finish_jobs();
    std::string error;
    while (!page.request_answered(&error)) app.frame();
    CHECK(error.empty());
    REQUIRE(page.take_open(app));
    CHECK_FALSE(project().save);
    CHECK(page.instrument_id() == "meter");
    std::ifstream saved(ws / "instruments" / "meter-copy" / "meter-copy.blueprint.toml");
    CHECK(std::string(std::istreambuf_iterator<char>(saved), {}).find("Unsaved") != std::string::npos);
}

TEST_CASE("tab row: a dot marks the data that the app window did not show") {
    namespace fs = std::filesystem;
    const fs::path ws = blueprint_test::fresh_dir("tab-dot-arrival");
    write_live_panel(ws, "loss");
    write_instrument(ws, "meter", "Meter");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    auto& app = fixture.app;
    InstrumentLoader loader({}, (ws / "data").string());
    loader.set_workspace(app.workspace());
    loader.scan((fs::path(app.workspace()) / "instruments").string());
    SavePrompt prompt;
    prompt.instruments.set_catalog(loader, nullptr);
    fixture.open("board");
    prompt.instruments.mark_tabs(app, true, {});
    fixture.finish_jobs();

    caliper_alive::AliveHostFrameInput in;
    in.workspace_dir = app.workspace();
    in.tabs = {{"board", (ws / "instruments/board/board.blueprint.toml").string()},
               {"meter", (ws / "instruments/meter/meter.blueprint.toml").string()}};
    in.attached = in.producer_alive = true;
    in.live_session = "run";
    // One frame of the app: the providers copied `updates` arrivals of the source of the board, and the window draws them.
    bool page_drawn = true;
    const auto frame = [&](std::uint64_t updates) {
        in.live_views = {{"loss", updates, static_cast<std::int64_t>(updates)}};
        caliper_alive::alive_host().sync(in);
        prompt.instruments.mark_tabs(app, page_drawn, {});
        app.session()->publish_frame();
        caliper_alive::alive_host().show(in);
        ui.frame([&] { fixture.page.draw(app, "headless", nullptr, false, &prompt); });
    };
    // The width of a tab has the room of its marks. ImGui measures a name in one draw and lays it out in the next.
    const auto width = [&](std::uint64_t updates) {
        for (int i = 0; i < 3; ++i) frame(updates);
        float rect[4] = {};
        REQUIRE(fixture.page.item_rect("tab:board", rect));
        return rect[2];
    };
    // Whether the list for each window of the person says that the board has newer data.
    const auto unread = [&] {
        const auto& tabs = prompt.instruments.tabs.list();
        return std::find_if(tabs.begin(), tabs.end(), [](const auto& tab) { return tab.id == "board"; })->unread;
    };
    const float plain = width(1);
    CHECK(width(2) == plain);   // the board is open

    // The last data arrives, and the person leaves the tab in the next frame.
    frame(3);
    fixture.open("meter");
    CHECK(width(3) == plain);
    CHECK_FALSE(unread());
    CHECK(width(4) > plain);   // data that the window did not draw
    CHECK(unread());

    // The dot goes when the window shows the board, and only later data brings it back. Home shows no instrument.
    fixture.open("board");
    CHECK(width(4) == plain);
    CHECK_FALSE(unread());
    page_drawn = false;
    frame(5);
    CHECK(unread());
    page_drawn = true;
    frame(5);
    CHECK_FALSE(unread());

    // A new run counts from the start.
    fixture.open("meter");
    frame(6);
    CHECK(unread());
    in.live_session = "run-2";
    frame(1);
    CHECK_FALSE(unread());
    frame(2);
    CHECK(unread());
    caliper_alive::alive_host().reset();
}

TEST_CASE("tab row: the marks in an answer to a browser page belong to the data that it holds") {
    namespace fs = std::filesystem;
    const fs::path ws = blueprint_test::fresh_dir("tab-dot-answer");
    write_live_panel(ws, "loss");
    write_instrument(ws, "meter", "Meter");
    PageSession fixture(ws);
    auto& app = fixture.app;
    auto& session = *app.session();
    InstrumentLoader loader({}, (ws / "data").string());
    loader.set_workspace(app.workspace());
    loader.scan((fs::path(app.workspace()) / "instruments").string());
    SavePrompt prompt;
    prompt.instruments.set_catalog(loader, nullptr);
    fixture.open("board");
    prompt.instruments.mark_tabs(app, true, {});
    fixture.finish_jobs();
    const auto live = std::make_shared<LiveCatalog>();
    REQUIRE(session.data_sources().set(caliper_builder::CatalogKind::live, live));

    caliper_alive::AliveHostFrameInput in;
    in.workspace_dir = app.workspace();
    in.tabs = {{"board", (ws / "instruments/board/board.blueprint.toml").string()},
               {"meter", (ws / "instruments/meter/meter.blueprint.toml").string()}};
    in.attached = in.producer_alive = true;
    in.live_session = "run";
    // The poll of a frame claims the data. The providers copy it later in the frame, and the marks follow the copies.
    const auto poll = [&](std::uint64_t updates) {
        in.live_views = {{"loss", updates, static_cast<std::int64_t>(4 * updates)}};
    };
    const auto rest_of_frame = [&] {
        const auto& view = in.live_views.front();
        const float value = static_cast<float>(view.step);
        LiveCatalog::ViewFrame data;
        data.name = view.name;
        data.kind = CALIPER_LIVE_KIND_HEATMAP;
        data.updates = view.updates;
        data.has_payload = true;
        data.dtype = caliper_builder::DType::f32;
        data.shape = {1};
        data.data = reinterpret_cast<const std::uint8_t*>(&value);
        data.payload_bytes = sizeof value;
        data.step = view.step;
        live->apply(true, "run", {data});
        caliper_alive::alive_host().sync(in);
        prompt.instruments.mark_tabs(app, true, {});
        session.publish_frame();
        caliper_alive::alive_host().show(in);
    };
    struct Answer {
        std::int64_t step;
        bool unread;
        bool operator==(const Answer& o) const { return step == o.step && unread == o.unread; }
    };
    const auto answer = [&] {
        caliper_builder::CommandInvocation request;
        request.name = "page.snapshot";
        request.args = {{"instrument", "board"}, {"window", "w"}};
        request.origin = caliper_builder::CommandOrigin::ui;
        request.client = request.connection = "browser";
        const auto result = session.invoke(std::move(request));
        REQUIRE_MESSAGE(result.ok, result.error.message);
        const auto page = nlohmann::json::parse(caliper_builder::command_result_value(result).dump());
        return Answer{page.at("frame").at("panels").at(0).at("slots").at(0).at("snapshot_step").get<std::int64_t>(),
                      page.at("tabs").at(0).value("unread", false)};
    };
    poll(1);
    rest_of_frame();
    CHECK(answer() == Answer{4, false});
    fixture.open("meter");   // a browser window keeps the board
    rest_of_frame();

    poll(2);
    CHECK(answer() == Answer{4, false});   // the request comes between the poll and the copies
    rest_of_frame();
    CHECK(answer() == Answer{8, true});
    caliper_alive::alive_host().reset();
}

// A workspace with the instrument "board", which has one ui panel "main" with this script. `data` has its sources and
// states, and `bind` their names in the panel.
static std::filesystem::path script_panel_workspace(const char* name, const char* script, const std::string& data,
                                                    const std::string& bind = "{}") {
    namespace blueprint = caliper_builder::blueprint;
    blueprint::Piece piece;
    piece.name = "script_panel";
    piece.version = 1;
    piece.ui = blueprint::Ui{16.0};
    piece.files["ui.luau"] = script;
    piece.hash = caliper_builder::programs::piece_hash(piece);
    auto parsed = blueprint::parse_toml("caliper_blueprint = 4\n" + data + R"(
[[panel]]
id = "main"
primitive = "ui"
bind = )" + bind + "\n");
    REQUIRE(parsed.ok());
    auto& board = parsed.blueprint;
    board.pieces.push_back(piece);
    blueprint::Program program;
    program.id = "p_main";
    program.panel = "main";
    program.piece = blueprint::PieceRef{piece.name, piece.version, piece.hash, blueprint::PieceFrom::inline_piece};
    board.programs.push_back(program);
    const std::filesystem::path ws = blueprint_test::fresh_dir(name);
    write_instrument(ws, "board", "Board");
    std::ofstream(ws / "instruments/board/board.blueprint.toml") << blueprint::to_toml(board);
    return ws;
}

TEST_CASE("blueprint page: a value that a piece writes does not end the refusal of its command") {
    const auto ws = script_panel_workspace("page-piece-notice", R"luau(
--!strict
local draws = 0
return {
    draw = function(_ctx: UiContext): ()
        draws += 1
        if draws == 1 then
            cmd.run("panel.data", { panel = "nowhere" })
        end
        state.set("draws", draws)
    end,
}
)luau", R"([[state]]
id = "draws"
type = "integer"
default = 0)");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    fixture.open("board");
    auto& page = fixture.page;
    const auto draw = [&] {
        fixture.app.frame();
        ui.frame(fixture.app, [&] { page.draw(fixture.app, "headless", nullptr); });
        return fixture.app.session()->frame_snapshot()->page->states.at("draws").get<int>();
    };
    // The queue refuses the command of the first draw before it takes the values of the later draws.
    while (draw() < 10) {}
    CHECK(page.stroke_runtime()->panel_notice("main").find("panel.data was refused") == 0);
}

TEST_CASE("blueprint page: the frame log names a new frame of another step") {
    const auto ws = script_panel_workspace("page-frame-log", R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local value = sources.tensor("value")
        ui.text(if value then tostring(value.values[1]) else "No value")
    end,
}
)luau", R"([[source]]
id = "value"
catalog = "live:value"
history = 8)", R"({ value = "value" })");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    fixture.open("board");
    auto& session = *fixture.app.session();
    REQUIRE(session.data_sources().set(caliper_builder::CatalogKind::live, std::make_shared<LiveCatalog>()));
    for (const int step : {4, 8})
        session.history().append_view("live:value", step, blueprint_test::f32("", "", {1}, {float(step)}).tensor);
    const auto draw = [&](int step) {
        blueprint_test::ok(session, "cursor.set", {{"step", step}});
        fixture.app.frame();
        ui.frame(fixture.app, [&] { fixture.page.draw(fixture.app, "headless", nullptr); });
        return nlohmann::json::parse(fixture.page.source_frame_json()).value("main", nlohmann::json::object());
    };
    const auto published = [&] {
        const auto out = fixture.page.stroke_runtime()->ui_panel_output("main");
        return out && out->published;
    };
    // The frame does not wait for the worker, thus the cursor moves on during each draw.
    caliper_ui::UiLiveWaitClock no_wait;
    no_wait.on_await = [](auto) { return false; };
    caliper_ui::UiLiveWaitClock::current() = &no_wait;
    int step = 8;
    nlohmann::json shown;
    do shown = draw(step = 12 - step);
    while (!published() || shown.at("shown_step") == shown.at("cursor_step"));
    CHECK(shown.at("marked_other_step") == true);
    CHECK(shown.at("held") == false);
    do shown = draw(step);
    while (shown.at("shown_step") != step);
    CHECK(shown.at("marked_other_step") == false);
    caliper_ui::UiLiveWaitClock::current() = nullptr;
}

// The reply of one evaluation, in the form that the wrapper of the model sends.
static caliper_builder::TensorData evaluation_reply(char name, int step) {
    const auto views = nlohmann::json::array({
        {"input", {28, 28}}, {"classification", {1, 795}}, {"probs", {1, 10}}, {"conv1.act", {32, 26, 26}},
        {"conv2.act", {64, 24, 24}}, {"dropout1.act", {64, 12, 12}}, {"fc1.act", {1, 128}},
        {"dropout2.act", {1, 128}}, {"fc2.act", {1, 10}}, {"occlusion", {530, 12}}});
    const std::string header = nlohmann::json{{"format", "instrument_eval/1"}, {"single", true},
        {"id", std::string(32, name)}, {"step", step}, {"views", views}}.dump();
    std::vector<float> data{static_cast<float>(header.size())};
    data.insert(data.end(), header.begin(), header.end());
    std::vector<float> values(784 + 795 + 10 + 32 * 26 * 26 + 64 * 24 * 24 + 64 * 12 * 12 + 256 + 10);
    values[784] = static_cast<float>(step);
    std::fill_n(values.begin() + 784 + 785, 20, 0.1f);
    data.insert(data.end(), values.begin(), values.end());
    for (int row = 0; row < 530; ++row) {
        data.push_back(1);
        data.push_back(static_cast<float>(step));
        data.insert(data.end(), 10, -2.302585f);
    }
    return blueprint_test::f32("", "", {1, static_cast<std::int64_t>(data.size())}, data).tensor;
}

TEST_CASE("blueprint page: Build keeps the pad and the result of Stroke Evidence") {
    const std::filesystem::path ws = blueprint_test::fresh_dir("page-stroke-build");
    const std::filesystem::path demo = CALIPER_EXAMPLES_DIR "/mnist";
    for (const char* part : {"pieces", "instruments/stroke_evidence"}) {
        std::filesystem::create_directories((ws / part).parent_path());
        std::filesystem::copy(demo / part, ws / part, std::filesystem::copy_options::recursive);
    }
    HeadlessPageUi ui;
    set_program_workspace([ws] { return ws.string(); });
    PageSession fixture(ws);
    fixture.open("stroke_evidence");
    auto& session = *fixture.app.session();
    auto& page = fixture.page;
    const auto draw = [&] {
        fixture.app.frame();
        ui.frame(fixture.app, [&] { page.draw(fixture.app, "headless", nullptr); });
        const auto* pen = page.stroke_runtime()->stroke_controller();
        REQUIRE(pen);
        return pen;
    };
    const auto* pen = draw();
    const std::string pad = pen->bindings.pad, catalog = pen->bindings.full.catalog, result(32, 'a');
    session.history().append_view(catalog, 5, evaluation_reply('a', 5));
    while (pen->displayed_id().empty()) pen = draw();

    // The square of the pad is at the top of its panel.
    const std::string stroke = "drag panel:" + pad + " .4 .2 to panel:" + pad + " .6 .25";
    const auto play = [&](const std::string& step) {
        BlueprintUiDriver driver(step, "");
        while (!driver.done() || !driver.released()) {
            driver.feed(page);
            driver.begin_draw("blueprint", fixture.app);
            draw();
            driver.finish_draw(page, fixture.app, {});
        }
        REQUIRE_MESSAGE(driver.error().empty(), driver.error());
        return draw();
    };
    pen = play(stroke);
    const auto revision = pen->revision();
    const auto ink = pen->pixels();
    REQUIRE(*std::max_element(ink.begin(), ink.end()) > 0);
    for (const bool build : {true, false, true}) {
        CAPTURE(build);
        page.builder()->set_build_mode(build);
        draw();
        pen = draw();
        CHECK(pen->revision() == revision);
        CHECK(pen->pixels() == ink);
        CHECK(pen->displayed_id() == result);
    }

    SUBCASE("A person draws in Build") {
        CHECK(play("click ui:" + pad + ":Clear")->pixels() == std::vector<float>(784));
        const auto drawn = play(stroke)->pixels();
        CHECK(*std::max_element(drawn.begin(), drawn.end()) > 0);
        page.builder()->set_build_mode(false);
        draw();
        CHECK(draw()->pixels() == drawn);
    }
    SUBCASE("A draft has its own ink and result") {
        // Build draws the draft, whose evaluations have other names. The page still shows the instrument.
        const std::string text = blueprint_test::read_text((demo / "instruments/stroke_evidence/stroke_evidence.blueprint.toml").string());
        blueprint_test::ok(session, "blueprint.new", {{"title", "Draft"}, {"staged", true}});
        blueprint_test::ok(session, "blueprint.set_text", {{"text", text}, {"staged", true}});
        do pen = draw();
        while (!page.stroke_runtime()->stroke_frame(pad));
        CHECK(pen->bindings.full.catalog != catalog);
        CHECK(pen->pixels() == std::vector<float>(784));
        CHECK(pen->displayed_id().empty());
        page.builder()->set_build_mode(false);
        pen = draw();
        CHECK(pen->bindings.full.catalog == catalog);
        while (pen->displayed_id().empty()) pen = draw();
        CHECK(pen->displayed_id() == result);
    }
    set_program_workspace({});
}

TEST_CASE("blueprint page: an edit of the pad with a held cursor counts and moves the page to the present step") {
    const std::filesystem::path ws = blueprint_test::fresh_dir("page-stroke-held");
    const std::filesystem::path demo = CALIPER_EXAMPLES_DIR "/mnist";
    for (const char* part : {"pieces", "instruments/stroke_evidence"}) {
        std::filesystem::create_directories((ws / part).parent_path());
        std::filesystem::copy(demo / part, ws / part, std::filesystem::copy_options::recursive);
    }
    HeadlessPageUi ui;
    set_program_workspace([ws] { return ws.string(); });
    PageSession fixture(ws);
    fixture.open("stroke_evidence");
    auto& session = *fixture.app.session();
    auto& page = fixture.page;
    const auto draw = [&] {
        fixture.app.frame();
        ui.frame(fixture.app, [&] { page.draw(fixture.app, "headless", nullptr); });
        const auto* pen = page.stroke_runtime()->stroke_controller();
        REQUIRE(pen);
        return pen;
    };
    const auto live = [&] { return session.frame_snapshot()->page->cursor.live; };
    const auto* pen = draw();
    const std::string pad = pen->bindings.pad;
    session.history().append_view(pen->bindings.full.catalog, 5, evaluation_reply('a', 5));
    while (pen->displayed_id().empty()) pen = draw();
    // The picture of the pad shows the cursor before the person acts on it.
    const auto hold = [&] {
        blueprint_test::ok(session, "cursor.set", {{"step", 5}});
        const auto shown = [&] { return page.stroke_runtime()->stroke_frame(pad); };
        do draw();
        while (live() || !shown() || shown()->cursor.live);
    };
    // Runs one step of the script. Returns the drawing after the page is live and the edit had its draws.
    const auto act = [&](const std::string& step) {
        const auto before = draw()->revision();
        BlueprintUiDriver driver(step, "");
        while (!driver.done() || !driver.released()) {
            driver.feed(page);
            driver.begin_draw("blueprint", fixture.app);
            draw();
            driver.finish_draw(page, fixture.app, {});
        }
        REQUIRE_MESSAGE(driver.error().empty(), driver.error());
        while (!live()) draw();
        CHECK(draw()->revision() > before);
        return draw()->pixels();
    };
    const auto columns = [](const std::vector<float>& ink) {
        std::set<std::size_t> out;
        for (std::size_t i = 0; i < ink.size(); ++i)
            if (ink[i] > 0) out.insert(i % 28);
        return out;
    };
    // The square of the pad is at the top of its panel.
    const std::string stroke = "drag panel:" + pad + " .4 .2 to panel:" + pad + " .6 .25", clear = "click ui:" + pad + ":Clear";
    const auto whole = columns(act(stroke));
    REQUIRE(whole.size() > 1);
    CHECK(columns(act(clear)).empty());

    hold();
    CHECK(columns(act(stroke)) == whole);
    hold();
    CHECK(columns(act(clear)).empty());
    hold();
    CHECK_FALSE(columns(act("click ui:" + pad + ":7")).empty());
    set_program_workspace({});
}

TEST_CASE("blueprint page: a press that leaves a field keeps its edit while an agent reads") {
    namespace cb = caliper_builder;
    const std::filesystem::path ws = blueprint_test::fresh_dir("page-field-press");
    write_instrument(ws, "meter", "Meter");
    write_text_panel(ws, "note");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    auto& app = fixture.app;
    auto& page = fixture.page;
    InstrumentLoader loader({}, (ws / "data").string());
    loader.set_workspace(app.workspace());
    loader.scan((std::filesystem::path(app.workspace()) / "instruments").string());
    SavePrompt prompt;
    prompt.instruments.set_catalog(loader, nullptr);
    fixture.open("board");
    page.builder()->set_build_mode(true);
    page.focus_panel("note");
    BlueprintUiDriver driver("", "");
    const auto draw = [&] {
        app.frame();
        prompt.frame(app);
        std::thread([&] {  // The read of an agent waits during each draw.
            cb::CommandInvocation read;
            read.name = "blueprint.get";
            read.origin = cb::CommandOrigin::mcp;
            app.session()->queue().submit(std::move(read));
        }).join();
        driver.begin_draw("blueprint", app);
        ui.frame(app, [&] {
            page.draw(app, "headless", nullptr, false, &prompt);
            page.finish_tab_input(app, prompt);
        });
        driver.finish_draw(page, app, {});
    };
    const auto play = [&](const std::string& script) {
        driver = BlueprintUiDriver(script, "");
        driver.set_save_prompt(&prompt);
        while (!driver.done() || !driver.released()) {
            driver.feed(page);
            draw();
        }
        REQUIRE_MESSAGE(driver.error().empty(), driver.error());
        // The reads of the agent wait in front of the command of the press.
        fixture.frames_until([&] { return !app.session()->queue().peek(); });
        fixture.finish_jobs();
        draw();
    };
    const auto has = [&](const char* id) { return app.session()->open_blueprint()->blueprint.find_panel(id) != nullptr; };
    draw();
    draw();
    play("press prop:id;type card");
    REQUIRE(has("note"));
    SUBCASE("Undo takes back the edit of the field") {
        play("press bar:undo");
        CHECK(has("note"));
        CHECK(app.session()->registry().history_state(1).redo.size() == 1);
        std::ifstream journal(ws / "journal/commands.jsonl");
        bool undone = false;
        for (std::string line; std::getline(journal, line);) {
            const auto entry = nlohmann::json::parse(line);
            if (entry.at("name") != "history.undo") continue;
            CHECK(entry.at("origin") == "builder");
            undone = true;
        }
        CHECK(undone);
    }
    SUBCASE("Save writes the edit of the field") {
        play("press bar:save");
        CHECK(has("card"));
        CHECK(SavePrompt::state(app) == SavePrompt::Unsaved::no);
    }
    SUBCASE("A project tab asks about the edit of the field") {
        play("press tab:meter");
        while (prompt.waiting() && !prompt.is_open()) draw();
        CHECK(prompt.is_open());
        CHECK(has("card"));
    }
    CHECK_MESSAGE(page.builder()->error().code.empty(), page.builder()->error().code);
}
