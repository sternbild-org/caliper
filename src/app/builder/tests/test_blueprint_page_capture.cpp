// Page captures and scene shots use the view of the requested instrument.
#include "app/api/command_gateway.h"
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/panel_renderer.h"
#include "app/builder/tests/runs_pane_fake_runner.h"
#include "app/builder/workspace_events.h"
#include "app/pages/instrument_page.h"
#include "app/pages/page_capture.h"
#include "blueprint_test_workspace.h"
#include "core/commands/command.h"
#include "core/commands/queue.h"
#include "core/session/events.h"
#include "core/session/frame_snapshot.h"
#include "core/session/page_snapshot.h"
#include "core/session/runner_commands.h"
#include "core/session/session.h"
#include "core/blueprint/format.h"
#include "protocol/caliper_codes.gen.h"
#include "protocol/net/wire.h"
#include "runtime/blueprint_runtime/blueprint_offscreen_canvas.h"
#include "runtime/live/live_attach.h"
#include "runtime/live/live_scene.h"
#include "runtime/live/live_views_scene.h"
#include "runtime/loading/loading_run.h"
#include "runtime/loading/workspace_loading.h"
#include "runtime/ui/sternbild_theme.h"
#include "runtime/ui/work_area.h"
#include "support/builder/page_session.h"
#include "support/gpu_skip.h"

#include <doctest/doctest.h>
#include <caliper/embed.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace caliper_host;
using blueprint_test::HeadlessPageUi;
using blueprint_test::PageSession;
using blueprint_test::write_live_panel;
using blueprint_test::write_text_panel;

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

namespace {

std::string trace_document(const std::string& title) {
    namespace bp = caliper_builder::blueprint;
    bp::Blueprint draft;
    draft.instrument.title = title;
    bp::Source coords;
    coords.id = "coords";
    coords.sql = "SELECT CAST(-1 AS DOUBLE) AS x, CAST(0 AS DOUBLE) AS y, CAST(0 AS DOUBLE) AS z "
                 "UNION ALL SELECT 0, 1, 0 UNION ALL SELECT 1, 0, 1";
    draft.sources.push_back(coords);
    bp::Panel panel{"world", bp::Primitive::scene};
    bp::Entity trace;
    trace.path = "trace";
    trace.draw = bp::DrawKind::lines;
    for (const std::string axis : {"x", "y", "z"}) trace.slots[axis] = "coords." + axis;
    trace.options = {{"mode", "strip"}, {"width_px", 4.0}};
    panel.entities.push_back(trace);
    draft.panels.push_back(panel);
    return bp::to_toml(draft);
}

void stage_trace(caliper_builder::Session& session) {
    blueprint_test::ok(session, "blueprint.new", {{"staged", true}});
    blueprint_test::ok(session, "blueprint.set_text", {{"staged", true}, {"text", trace_document("Staged Trace")}});
}

void draw_trace(PageSession& fixture, BlueprintOffscreen& canvas) {
    auto draw = [&] {
        fixture.app.frame();
        fixture.app.session()->publish_frame();
        std::vector<std::uint8_t> pixels;
        std::string why;
        const bool drawn = canvas.render(1, [&](const ImRect&) {
            fixture.page.draw(fixture.app, "headless", nullptr, false, nullptr, false, nullptr, true);
        }, &pixels, &why);
        REQUIRE_MESSAGE(drawn, why);
    };
    draw();
    fixture.finish_jobs();
    draw();
    REQUIRE(fixture.page.scene_ready("world"));
}

}  // namespace

TEST_CASE("a staged scene uses the requested orbit in its next image and camera preset" * doctest::test_suite("gpu")) {
    using blueprint_test::ok;
    PageSession fixture(blueprint_test::fresh_dir("staged-camera"));
    auto& session = *fixture.app.session();
    fixture.app.set_panel_renderer(BlueprintPage::make_panel_renderer([&session] { return &session; }));
    stage_trace(session);
    const auto image = [&] { return ok(session, "panel.render", {{"id", "world"}}).at("png_base64"); };
    const auto original = image();
    const auto initial = ok(session, "camera.get", {{"panel", "world"}}).at("orbit");
    CHECK(initial.at("distance").get<double>() > 0.0);
    const nlohmann::json orbit = {{"target", {0, 0, 0}}, {"distance", 5}, {"azimuth", 55}, {"elevation", 20}};
    const auto moved = ok(session, "camera.set", {{"panel", "world"}, {"orbit", orbit}});
    CHECK(moved.at("orbit") == orbit);
    CHECK(ok(session, "camera.get", {{"panel", "world"}}).at("orbit") == orbit);
    const auto changed = image();
    CHECK(changed != original);
    ok(session, "camera.save", {{"panel", "world"}, {"name", "side"}});
    ok(session, "camera.set", {{"panel", "world"}, {"orbit", initial}});
    CHECK(image() == original);
    ok(session, "camera.set", {{"panel", "world"}, {"view", "side"}});
    CHECK(image() == changed);
    CHECK(session.open_blueprint_staged());
}

TEST_CASE("reveal uses the document camera after an offscreen move" * doctest::test_suite("gpu")) {
    using blueprint_test::ok;
    std::string why;
    auto canvas = BlueprintOffscreen::create(960, 600, 1.0f, &why);
    if (!canvas) {
        CALIPER_NOTE_NO_GPU("no offscreen canvas: " << why);
        return;
    }
    canvas->with_context([&] {
        PageSession fixture(blueprint_test::fresh_dir("camera-reveal"));
        auto& session = *fixture.app.session();
        fixture.app.set_panel_renderer(BlueprintPage::make_panel_renderer([&session] { return &session; }));
        stage_trace(session);
        const auto original = session.open_blueprint()->text;
        const auto initial = ok(session, "camera.get", {{"panel", "world"}}).at("orbit");
        nlohmann::json orbit = {{"target", {0, 0, 0}}, {"distance", 9}, {"azimuth", -35}, {"elevation", 30}};
        ok(session, "camera.set", {{"panel", "world"}, {"orbit", orbit}});
        CHECK(ok(session, "camera.get", {{"panel", "world"}}).at("orbit").at("distance") == 9.0);
        REQUIRE(ok(session, "blueprint.check", {{"reveal", true}}).at("revealed") == true);
        CHECK(session.displayed_open_blueprint()->text == original);
        fixture.page.enter(fixture.app);
        draw_trace(fixture, *canvas);
        const auto shown = ok(session, "camera.get", {{"panel", "world"}}).at("orbit");
        CHECK(shown.at("azimuth") == initial.at("azimuth"));
        CHECK(shown.at("elevation") == initial.at("elevation"));
        CHECK(shown.at("distance") != orbit.at("distance"));
    });
}

TEST_CASE("a staged panel never moves the visible scene with the same name" * doctest::test_suite("gpu")) {
    using blueprint_test::ok;
    std::string why;
    auto canvas = BlueprintOffscreen::create(960, 600, 1.0f, &why);
    if (!canvas) {
        CALIPER_NOTE_NO_GPU("no offscreen canvas: " << why);
        return;
    }
    canvas->with_context([&] {
        PageSession fixture(blueprint_test::fresh_dir("camera-other"));
        auto& session = *fixture.app.session();
        fixture.app.set_panel_renderer(BlueprintPage::make_panel_renderer([&session] { return &session; }));
        ok(session, "blueprint.new");
        ok(session, "blueprint.set_text", {{"text", trace_document("Visible Trace")}});
        fixture.page.enter(fixture.app);
        draw_trace(fixture, *canvas);
        const auto visible = ok(session, "camera.get", {{"panel", "world"}});
        BlueprintPage::ScenePanelProbe before, after;
        REQUIRE(fixture.page.scene_probe("world", &before));

        ok(session, "blueprint.new", {{"staged", true}});
        caliper_builder::CommandInvocation missing;
        missing.origin = caliper_builder::CommandOrigin::ui;
        missing.name = "camera.get";
        missing.args = {{"panel", "world"}};
        const auto refused = session.invoke(std::move(missing));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.error.code == caliper_codes::kPanelNotFound);

        ok(session, "blueprint.set_text", {{"staged", true}, {"text", trace_document("Staged Trace")}});
        const nlohmann::json orbit = {{"target", {0, 0, 0}}, {"distance", 5}, {"azimuth", 55}, {"elevation", 20}};
        ok(session, "camera.set", {{"panel", "world"}, {"orbit", orbit}});
        draw_trace(fixture, *canvas);
        CHECK(ok(session, "camera.get", {{"panel", "world"}}).at("orbit") == orbit);
        REQUIRE(fixture.page.scene_probe("world", &after));
        CHECK(after.drawn == before.drawn);

        ok(session, "history.undo", {{"steps", 2}});
        draw_trace(fixture, *canvas);
        CHECK_FALSE(session.open_blueprint_staged());
        CHECK(ok(session, "camera.get", {{"panel", "world"}}) == visible);
    });
}

TEST_CASE("camera.set refuses view and orbit together and preserves the camera" * doctest::test_suite("gpu")) {
    using blueprint_test::ok;
    PageSession fixture(blueprint_test::fresh_dir("camera-arguments"));
    auto& session = *fixture.app.session();
    fixture.app.set_panel_renderer(BlueprintPage::make_panel_renderer([&session] { return &session; }));
    stage_trace(session);
    const auto camera = [&] { return ok(session, "camera.get", {{"panel", "world"}}).at("orbit"); };
    const auto saved = camera();
    ok(session, "camera.save", {{"panel", "world"}, {"name", "start"}});
    auto orbit = saved;
    orbit["distance"] = saved.at("distance").get<double>() * 2;
    const auto moved = ok(session, "camera.set", {{"panel", "world"}, {"orbit", orbit}}).at("orbit");
    REQUIRE(moved != saved);

    caliper_builder::CommandInvocation both;
    both.origin = caliper_builder::CommandOrigin::ui;
    both.name = "camera.set";
    orbit["distance"] = saved.at("distance").get<double>() * 3;
    both.args = {{"panel", "world"}, {"view", "start"}, {"orbit", orbit}};
    const auto result = session.invoke(std::move(both));
    CHECK_FALSE(result.ok);
    CHECK(result.error.code == caliper_codes::kCommandInvalidArgs);
    CHECK(camera() == moved);
    ok(session, "camera.set", {{"panel", "world"}, {"view", "start"}});
    CHECK(camera().at("distance") == saved.at("distance"));
}

TEST_CASE("a retained panel renderer refuses calls after its page or session closes") {
    namespace cb = caliper_builder;
    HeadlessPageUi ui;
    PageSession fixture(blueprint_test::fresh_dir("retained-panel-renderer"));
    int reads = 0;
    auto renderer = BlueprintPage::make_panel_renderer([&] {
        ++reads;
        return fixture.app.session();
    }, {}, &fixture.page);
    fixture.app.set_panel_renderer(renderer);
    SUBCASE("the page closes") { fixture.page.shutdown(); }
    SUBCASE("the session closes") { fixture.app.close(); }
    SUBCASE("the renderer is replaced") { fixture.app.set_panel_renderer(nullptr); }
    cb::blueprint::Blueprint blueprint;
    cb::PanelData data;
    const auto rendered = renderer->render_panel(blueprint, data, 32, 32);
    REQUIRE(rendered.error);
    CHECK(rendered.error.code == caliper_codes::kCommandNotAvailable);
    const auto checked = renderer->check_blueprint(blueprint, {}, 32, 32);
    REQUIRE(checked.error);
    CHECK(checked.error.code == caliper_codes::kCommandNotAvailable);
    CHECK(reads == 0);
}

namespace {

struct MixedLiveScene {
    CaliperCore* core = nullptr;
    ~MixedLiveScene() {
        if (core) caliper_core_shutdown(core);
    }
    bool open(std::string* why) {
        CaliperCoreDesc desc{};
        desc.struct_size = sizeof desc;
        desc.renderer = CALIPER_RENDERER_DEFAULT;
        core = caliper_core_create(&desc);
        if (!core) return false;
        CaliperCanvasDesc canvas{};
        canvas.struct_size = sizeof canvas;
        canvas.mode = CALIPER_CANVAS_OFFSCREEN;
        canvas.width = canvas.height = 64;
        canvas.content_scale = 1.0f;
        if (caliper_core_attach_canvas(core, nullptr, &canvas) != 1) return false;
        if (!caliper_live_views::scene_open(core, "model", {CALIPER_NET_SPACE_3D, "+y", ""}, why)) return false;
        auto* view = caliper_live_views::scene_view(core, "model");
        if (!view) return false;
        caliper_net::wire::SceneUpdate update;
        update.path = "cloud";
        update.part = CALIPER_NET_PART_POINTS;
        update.params = caliper_net::Json::object();
        const float point[] = {0, 0, 0};
        caliper_net::wire::Section positions;
        positions.name = "positions";
        positions.dtype = CALIPER_NET_DTYPE_F32;
        positions.shape = {1, 3};
        positions.data = reinterpret_cast<const std::uint8_t*>(point);
        positions.size = sizeof point;
        update.arrays.push_back(positions);
        return view->apply(update, why);
    }
};

std::string mixed_trace_document(const std::string& title) {
    namespace bp = caliper_builder::blueprint;
    auto parsed = bp::parse_toml(trace_document(title));
    REQUIRE(parsed.ok());
    parsed.blueprint.panels.front().bind[bp::kSceneSlot].bindings = {"live:model"};
    return bp::to_toml(parsed.blueprint);
}

}  // namespace

TEST_CASE("a mixed scene capture uses the window camera and keeps a staged orbit separate" * doctest::test_suite("gpu")) {
    using blueprint_test::ok;
    std::string why;
    auto canvas = BlueprintOffscreen::create(960, 600, 1.0f, &why);
    if (!canvas) {
        CALIPER_NOTE_NO_GPU("no offscreen canvas: " << why);
        return;
    }
    // The live core creates and destroys its own current ImGui context.
    MixedLiveScene live;
    REQUIRE_MESSAGE(live.open(&why), why);
    canvas->with_context([&] {
        PageSession fixture(blueprint_test::fresh_dir("mixed-window-camera"));
        auto& session = *fixture.app.session();
        fixture.page.set_live_core([&] { return live.core; });
        fixture.app.set_panel_renderer(BlueprintPage::make_panel_renderer(
            [&] { return fixture.app.session(); }, {}, &fixture.page));
        ok(session, "blueprint.new");
        ok(session, "blueprint.set_text", {{"text", mixed_trace_document("Visible Mixed Scene")}});
        fixture.page.enter(fixture.app);
        draw_trace(fixture, *canvas);
        const auto image = [&] { return ok(session, "panel.render", {{"id", "world"}}).at("png_base64"); };
        const auto original = image();
        BlueprintPage::ScenePanelProbe before, after;
        REQUIRE(fixture.page.scene_probe("world", &before));
        const nlohmann::json visible_orbit = {{"target", {0, 0, 0}}, {"distance", 7}, {"azimuth", -35}, {"elevation", 30}};
        const auto applied = ok(session, "camera.set", {{"panel", "world"}, {"orbit", visible_orbit}}).at("orbit");
        CHECK(applied.at("elevation").get<double>() == doctest::Approx(30.0));
        CHECK(image() != original);
        CHECK(ok(session, "camera.get", {{"panel", "world"}}).at("orbit") == applied);
        REQUIRE(fixture.page.scene_probe("world", &after));
        CHECK(after.scene_frames > before.scene_frames);
        const auto visible = ok(session, "camera.get", {{"panel", "world"}});

        ok(session, "blueprint.new", {{"staged", true}});
        ok(session, "blueprint.set_text", {{"staged", true}, {"text", mixed_trace_document("Staged Mixed Scene")}});
        const auto staged_original = image();
        const auto initial = ok(session, "camera.get", {{"panel", "world"}}).at("orbit");
        const nlohmann::json staged_orbit = {{"target", {0, 0, 0}}, {"distance", 4}, {"azimuth", 55}, {"elevation", 20}};
        ok(session, "camera.set", {{"panel", "world"}, {"orbit", staged_orbit}});
        CHECK(ok(session, "camera.get", {{"panel", "world"}}).at("orbit") == staged_orbit);
        CHECK(image() != staged_original);
        REQUIRE(fixture.page.scene_probe("world", &before));
        CHECK(before.drawn == after.drawn);
        SUBCASE("Undo restores the visible panel") {
            ok(session, "history.undo", {{"steps", 2}});
            draw_trace(fixture, *canvas);
            CHECK_FALSE(session.open_blueprint_staged());
            CHECK(ok(session, "camera.get", {{"panel", "world"}}) == visible);
        }
        SUBCASE("Reveal starts with the instrument camera") {
            REQUIRE(ok(session, "blueprint.check", {{"reveal", true}}).at("revealed") == true);
            draw_trace(fixture, *canvas);
            const auto shown = ok(session, "camera.get", {{"panel", "world"}}).at("orbit");
            CHECK(shown.at("azimuth") == initial.at("azimuth"));
            CHECK(shown.at("elevation") == initial.at("elevation"));
            CHECK(shown.at("distance") != staged_orbit.at("distance"));
        }
    });
}
