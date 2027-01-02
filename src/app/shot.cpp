// Windowless app entry point for caliper shot. The frame thread owns the
// session and offscreen canvas. A launch or capture error fails the command.
#include "app/pages/page_capture.h"
#include "app/shell/shot.h"

#include "protocol/caliper_codes.gen.h"
#include "app/api/app_api.h"
#include "app/api/process_start.h"
#include "protocol/base/app_paths.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "app/platform/background_process.h"
#if CALIPER_WITH_BUILDER
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include <core/session/session.h>
#endif
#include "app/builder/app_hooks.h"
#include "app/builder/workspace_events.h"
#include "app/builder/blueprint_page.h"
#include "runtime/embed/core_lifecycle.h"
#include "protocol/env_gen.h"
#include "core/stores/export_service.h"
#include "runtime/instrument_host/host_services.h"
#include "core/jobs/job_system.h"
#include "core/names_gen.h"
#include "runtime/instrument_host/negotiation.h"
#include "app/pages/instrument_page.h"
#include "app/shell/stop_request.h"
#include "runtime/renderer/host_renderer.h"
#include "runtime/ui/dock_layout.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"
#include "runtime/ui/ui_recovery.h"

#include <imgui.h>

#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <random>
#include <regex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace caliper_host {

namespace {

namespace fs = std::filesystem;

int fail(const std::string& message) {
    std::fprintf(stderr, "caliper: %s\n", message.c_str());
    return 1;
}

// A new, empty folder under the system's temporary folder, or "" when none
// could be made.
fs::path make_temp_root() {
    std::error_code ec;
    const fs::path base = fs::temp_directory_path(ec);
    if (ec) return {};
    std::random_device rd;
    for (int attempt = 0; attempt < 16; ++attempt) {
        char name[48];
        std::snprintf(name, sizeof name, "caliper-shot-%08x%08x", rd(), rd());
        const fs::path dir = base / name;
        if (fs::create_directory(dir, ec) && !ec) return dir;
    }
    return {};
}

// Everything a shot sets up, torn down in the app's order (CaliperApp::
// cleanup) whichever way the shot ends.
struct ShotSession {
    // With --api, SIGINT and SIGTERM end the frames from before the API file exists until it is gone.
    // As a member, it puts the earlier handlers back after the destructor removed the file.
    std::optional<SignalStop> stop;
    fs::path temp_root;                      // removed last, when set
    std::unique_ptr<AppSession> session;     // closed first, before the host's stores
    std::unique_ptr<AppApi> api;             // stopped next: it sends the answers of the closed session
    std::unique_ptr<InstrumentLoader> loader;
    std::unique_ptr<InstrumentPage> page;    // the dock-hint sink points into it
    std::unique_ptr<BlueprintPage> blueprint_page;     // its records go after the canvas
    std::unique_ptr<HostRenderer> renderer;
    bool ui_context = false;
    bool canvas = false;
    bool services = false;

    ~ShotSession() {
#if CALIPER_WITH_BUILDER
        set_program_workspace({});
#endif
        if (session) {
            // panel.render's canvas shares the shot's font atlas: it goes
            // while the shot's UI context is still there.
            session->set_panel_renderer(nullptr);
            session->close();
        }
        if (api) {
            api->stop();
            api->set_command_gateway(nullptr);
        }
        if (blueprint_page) blueprint_page->shutdown();
        if (services) {
            // Workers first: a job may hold a pointer into instrument state.
            host_job_system().cancel_all_and_join();
            if (loader) loader->close_all();
            set_dock_hint_sink(nullptr, nullptr);
            services_set_renderer(nullptr);
            services_shutdown();
        }
        loader.reset();
        page.reset();
        if (canvas) renderer->canvas_shutdown();
        blueprint_page.reset();
        renderer.reset();
        if (ui_context) core_destroy_ui_context();
        if (!temp_root.empty()) {
            caliper::set_app_data_dir_override("");
            std::error_code ec;
            fs::remove_all(temp_root, ec);
        }
    }
};

} // namespace

int run_shot(const CommandLine& cl) {
    // No Dock icon and no menu bar, before anything that could create either.
    use_background_activation_policy();

    const std::string& id = cl.launch_id;
    const int W = cl.width, H = cl.height;

    // The image's folder must exist; checked first, so a typo costs no render.
    std::error_code ec;
    const fs::path out = fs::absolute(fs::path(cl.out), ec).lexically_normal();
    if (ec || !out.has_filename())
        return fail("cannot write " + cl.out + ": not a file name");
    if (fs::is_directory(out, ec))
        return fail("cannot write " + out.string() + ": it is a folder");
    if (!fs::is_directory(out.parent_path(), ec))
        return fail("cannot write " + out.string() + ": the folder " +
                    out.parent_path().string() + " does not exist");

    // The folders the app searches, worked out before any folder is created:
    // the user instruments folder is the app's, even when the data root below
    // is a temporary one.
    const std::string user_dir = caliper::user_instruments_dir();
    const std::string shipped_dir = caliper::shipped_instruments_dir();
    const char* data_env = std::getenv(caliper_env::kDataDir);
    const bool own_root = !(data_env && *data_env);

    WorkspaceEvents workspace_events;   // ends after the session, which gives each waiting reader its last event
    ShotSession s;
    if (own_root) {
        s.temp_root = make_temp_root();
        if (s.temp_root.empty())
            return fail("cannot create a temporary data folder for the shot");
    }
    const fs::path data_root =
        own_root ? s.temp_root : fs::path(caliper::app_data_location());

    // The instrument, found as the app finds it, the workspace's blueprint-based
    // instruments included. Scanning reads manifests only and creates nothing.
    const std::string workspace =
        workspace_choice(cl, std::getenv(caliper_env::kWorkspace), (data_root / "workspace").string()).dir;
    s.loader = std::make_unique<InstrumentLoader>(host_caps(), (data_root / "data").string(), &host_job_system());
    InstrumentLoader& loader = *s.loader;
    loader.set_workspace(workspace);
    loader.scan(instrument_search_dirs(cl.instrument_dirs, std::getenv(caliper_env::kInstrumentPath),
                                       user_dir, shipped_dir, workspace));
    int idx = loader.find(id);
    if (idx >= 0 && loader.at(idx).status != InstrumentStatus::Ready)
        return fail(id + " cannot be launched (" +
                    instrument_status_word(loader.at(idx).status) +
                    "): " + loader.at(idx).status_text);
    // An instrument written as a blueprint draws the blueprint page
    // (builder/blueprint_page.h): one in the workspace's instruments/ folder opens
    // with instrument.open under its folder's name, one found elsewhere is
    // drawn from its file. An id that no search folder has, written as a
    // workspace's instrument id (no dots), names a blueprint-based instrument of
    // the workspace that a command script may still build. Either opens once
    // the workspace is open and the script, if any, is done.
    std::string blueprint_id;     // instrument.open's id
    std::string blueprint_file;   // a blueprint-based instrument's file outside the workspace
    if (idx >= 0 && loader.at(idx).manifest.kind == InstrumentKind::Blueprint) {
        if (!loader.check_blueprint(idx))
            return fail(id + " failed to launch: " + loader.at(idx).status_text);
        const fs::path folder(loader.at(idx).folder);
        std::error_code wec;
        if (fs::equivalent(folder.parent_path(), fs::path(workspace) / "instruments", wec))
            blueprint_id = folder.filename().string();
        else
            blueprint_file = loader.at(idx).blueprint_path;
        idx = -1;
    } else if (idx < 0 && BlueprintPage::built() && std::regex_match(id, std::regex("[a-z][a-z0-9_-]{0,63}"))) {
        blueprint_id = id;
    }
    const bool blueprint_shot = !blueprint_id.empty() || !blueprint_file.empty();
    if (idx < 0 && !blueprint_shot)
        return fail("no instrument with the id " + id +
                    " in the search folders (caliper list shows them)");

    // The stores, the instrument's data folder and the display font path
    // resolve under the temporary root from here on.
    if (own_root) caliper::set_app_data_dir_override(s.temp_root.string());

    // The renderer's offscreen canvas: Metal on macOS, Vulkan on Windows. There
    // is no fallback renderer, so a renderer that is not there or cannot start
    // is refused with its reason.
    std::string refusal;
    s.renderer = core_select_renderer(&refusal);
    if (!s.renderer) return fail("shot cannot draw offscreen: " + refusal);

    // The UI contexts and the house style, as the app makes them, but with no
    // imgui.ini: nothing is read, so the layout is a first run's, and nothing
    // is written.
    core_create_ui_context();
    s.ui_context = true;
    ImGui::GetIO().IniFilename = nullptr;
    sternbild::FontPaths fonts = sternbild::default_font_paths();
    // The display face draws only the landing's wordmark, which the instrument
    // page has not; it is loaded only when CALIPER_DISPLAY_FONT names it.
    if (const char* f = std::getenv(caliper_env::kDisplayFont); !f || !*f)
        fonts.display_font.clear();
    sternbild::load_fonts(fonts);
    sternbild::apply_style();

    if (!s.renderer->canvas_init(nullptr, HostRenderer::CANVAS_OFFSCREEN, W, H))
        return fail("shot cannot draw offscreen: " +
                    renderer_start_refusal(s.renderer->name(), s.renderer->start_error()));
    s.canvas = true;

    // Services, the dock-hint sink and the bridge, in the app's order.
    s.page = std::make_unique<InstrumentPage>();
    InstrumentPage& page = *s.page;
    services_init();
    workspace_events.start();
    s.services = true;
    set_dock_hint_sink(
        [](void* layout, const char* title, uint32_t role) {
            static_cast<DockLayout*>(layout)->hint(title, role);
        },
        &page.dock_layout());
    services_set_renderer(s.renderer.get());

    bool chromeless = false;
    if (const char* c = std::getenv(caliper_env::kChromeless)) chromeless = std::strcmp(c, "1") == 0;

    // Launched as CALIPER_AUTOLAUNCH launches it, before the first frame.
    if (!blueprint_shot) {
        const UiCheckpoint ui_checkpoint = UiCheckpoint::store();
        if (!loader.launch(idx, instrument_host_proto())) {
            ui_checkpoint.recover();
            return fail(id + " failed to launch: " + loader.at(idx).status_text);
        }
        page.enter();
    }
    // The instrument the page shows, -1 while the blueprint page shows; a launch
    // through the API, and an instrument.open, change it.
    int current = idx;
    // A standalone shot needs the piece output in the frame it captures.
    // The plot settle frames cannot guarantee that a live piece has loaded.
    const bool serve_api = api_wanted(cl);
    s.blueprint_page = std::make_unique<BlueprintPage>(/*live_pieces=*/serve_api);
    BlueprintPage& blueprint_page = *s.blueprint_page;
    bool on_blueprint = blueprint_shot;

    // A launch through the API or the session's app.launch: the page shows
    // that instrument from this frame on. The instrument shown goes first, as
    // Home takes it in the app; when the new one fails to launch, the previous
    // one is launched again, and `lost` is set when that fails too and the
    // shot has no instrument left.
    bool lost = false;
    auto launch = [&](const std::string& want_id) -> LaunchOutcome {
        const int want = loader.find(want_id);
        if (want < 0)
            return {404,
                    "no instrument with the id " + want_id + " in the search folders (GET /v0/instruments lists them)",
                    caliper_codes::kAppInstrumentNotFound};
        const InstrumentEntry& w = loader.at(want);
        if (want == current) return {200, launched_json(w.manifest.id, w.manifest.version, true), ""};
        if (w.status != InstrumentStatus::Ready)
            return {409, want_id + " cannot be launched (" + instrument_status_word(w.status) + "): " + w.status_text,
                    caliper_codes::kAppLaunchRefused};
        host_job_system().cancel_all_and_join();
        if (current >= 0) loader.teardown(current);
        {
            const UiCheckpoint ui_checkpoint = UiCheckpoint::store();
            if (loader.launch(want, instrument_host_proto())) {
                current = want;
                page.enter();
                if (on_blueprint) blueprint_page.leave();
                on_blueprint = false;
                return {200, launched_json(loader.at(want).manifest.id, loader.at(want).manifest.version, false),
                        ""};
            }
            ui_checkpoint.recover();
        }
        const LaunchOutcome failed{409, want_id + " failed to launch: " + loader.at(want).status_text,
                                   caliper_codes::kAppLaunchFailed};
        if (current < 0) return failed;   // the blueprint page stays
        const UiCheckpoint ui_checkpoint = UiCheckpoint::store();
        if (loader.launch(current, instrument_host_proto())) {
            page.enter();
            return failed;
        }
        ui_checkpoint.recover();
        lost = true;
        return failed;
    };

    // The builder session (builder/app_session.h) for the workspace of the
    // command line, drained where the API's calls are taken. Its capture.frame
    // reads back the canvas at the end of the frame drawn next. Without
    // CALIPER_DATA_DIR the default workspace is under the temporary root.
    using caliper_api::CaptureContent;
    std::optional<CaptureContent> capture_wanted;
    std::vector<uint64_t> window_requests, page_requests;
    bool page_only = false;
    s.session = std::make_unique<AppSession>();
    {
        AppSession::Hooks h = app_session_hooks();
        h.instruments_json = [&] { return instruments_json(loader); };
        h.launch = [&launch](const std::string& id, const caliper_api::CommandSource&) { return launch(id); };
        h.started_library = [&loader, &current](const std::string& want) -> std::optional<std::string> {
            const int i = loader.find(want);
            return i < 0 ? std::nullopt : started_library(loader.at(i), i == current);
        };
        h.request_capture = [&](CaptureContent content) { capture_wanted = content; };
        auto options = app_session_options(cl, /*scripts_allowed=*/true);
#if CALIPER_WITH_BUILDER
        // A headless capture can serve the same event requests as the window.
        options.events = workspace_events.ring;
#endif
        s.session->start(std::move(options), std::move(h));
#if CALIPER_WITH_BUILDER
        // Scene and UI pieces pinned to the workspace resolve against the
        // session's workspace, or an external blueprint instrument's folder
        // when its pieces live beside the blueprint file.
        set_program_workspace([&s, workspace, blueprint_file]() -> std::string {
            if (!blueprint_file.empty()) {
                std::error_code pec;
                if (s.session && !s.session->workspace().empty() &&
                    fs::is_directory(fs::path(s.session->workspace()) / "pieces", pec)) {
                    return s.session->workspace();
                }
                const fs::path bp_dir = fs::path(blueprint_file).parent_path();
                if (!bp_dir.empty() && fs::is_directory(bp_dir / "pieces", pec)) {
                    return bp_dir.string();
                }
                return (s.session && !s.session->workspace().empty()) ? s.session->workspace() : workspace;
            }
            return (s.session && !s.session->workspace().empty()) ? s.session->workspace() : workspace;
        });
#endif
        // panel.render draws on a canvas that shares this canvas's font atlas.
        s.session->set_panel_renderer(BlueprintPage::make_panel_renderer(
            [&s] { return s.session->session(); }, {}, s.blueprint_page.get()));
        // A blueprint-based instrument needs the workspace, also the default one.
        if (blueprint_shot) s.session->ensure_open();
    }

    // Caliper API (--api) while the frames are drawn. The canvas is offscreen,
    // so a capture is read back from it at the end of a frame, as the image is.
    // SIGINT and SIGTERM then end the frames after the one being drawn, and
    // the shot writes its image as usual.
    if (serve_api) {
        s.stop.emplace(std::vector<int>{SIGINT, SIGTERM});
        s.api = std::make_unique<AppApi>();
        // Its command endpoints serve the session's command layer, from the
        // first request on.
        s.api->set_command_gateway(s.session->command_gateway());
        std::string why;
        // The API file goes into the data folder above, so a shot without
        // CALIPER_DATA_DIR never replaces the running app's api.json.
        if (!s.api->start(cl, "", data_root.string(), AppApi::StartedBy::person, std::cout, &why))
            return fail("cannot start " + std::string(caliper_names::kProductHttpApiTitle) + ": " + why);
    }
    const auto stopped = [&s] { return s.stop && s.stop->request().requested(); };

    // Match the app cadence so instrument jobs and workers get the same time.
    constexpr int kShotFramesPerSecond = 60;
    ImGuiIO& io = ImGui::GetIO();
    JobsTray tray;
    using clock = std::chrono::steady_clock;
    const auto start = clock::now();
    double last = 0.0;
    bool alive = true;
    int frames = 0;
    // The blueprint page's plots fit their data over their first frames, so it is
    // drawn at least this many frames after it opens.
    constexpr int kBlueprintSettle = 10;
    int blueprint_frames = 0;
    bool blueprint_asked = false;     // instrument.open of a blueprint shot was sent
    bool blueprint_waiting = blueprint_shot;   // and has not opened the page yet
    // A command script keeps the frames coming until it is done, and a blueprint
    // page until it has opened and settled. The image needs one frame, also when
    // the stop came before it.
    for (int f = 0; (f < cl.frames || s.session->script_running() || blueprint_waiting ||
                     (on_blueprint && blueprint_frames < kBlueprintSettle) ||
                     !page_requests.empty() || !window_requests.empty() || page_only) &&
                    alive && (f == 0 || page_only || !stopped());
         ++f) {
        // The API's calls of this frame: the instruments now, before the
        // frame is drawn, and captures once it is rendered. take() also hands
        // the commands to the session, a launch with them.
        if (s.api && !stopped()) {
            for (const caliper_api::Call& c : s.api->take()) {
                if (c.kind == caliper_api::Call::Kind::Instruments) {
                    s.api->reply(c.ticket, 200, instruments_json(loader));
                } else if (c.kind == caliper_api::Call::Kind::Capture) {
                    auto& requests = caliper_api::capture_content(c.origin) == CaptureContent::window
                        ? window_requests : page_requests;
                    requests.push_back(c.ticket);
                } else {
                    s.api->reply_error(c.ticket, 404, "a headless shot serves no audio clip");
                }
            }
        }
        s.session->frame();
        if (lost)
            return fail(loader.at(current).manifest.id + " failed to launch again after a launch: " +
                        loader.at(current).status_text);
        // A blueprint shot opens its instrument once the workspace is open and the
        // command script is done, so a script can build the instrument first.
        if (blueprint_waiting) {
            const std::string why = s.session->open_error();
            if (!why.empty()) return fail("cannot open the workspace for " + id + ": " + why);
            if (!blueprint_file.empty() && s.session->session() && !s.session->script_running()) {
                std::string error;
                if (!blueprint_page.enter_file(*s.session, blueprint_file, &error))
                    return fail(id + " failed to launch: " + error);
                blueprint_waiting = false;
                blueprint_frames = 0;
            } else if (!blueprint_id.empty() && !blueprint_asked && !s.session->script_running()) {
                blueprint_asked = blueprint_page.request_open(*s.session, blueprint_id);
            }
            std::string error;
            if (blueprint_page.request_answered(&error) && !error.empty())
                return fail("no instrument with the id " + id + " in the search folders or the workspace (" + error +
                            ")");
        }
        // Every instrument.open that succeeded shows the blueprint page, as in the
        // app: the instrument shown goes first.
        if (blueprint_page.take_open(*s.session)) {
            if (current >= 0) {
                host_job_system().cancel_all_and_join();
                loader.teardown(current);
                current = -1;
            }
            blueprint_page.enter(*s.session);
            on_blueprint = true;
            blueprint_waiting = false;
            blueprint_frames = 0;
        }
        if (f > 0)
            std::this_thread::sleep_until(start + std::chrono::microseconds(
                                                      (int64_t)f * 1000000 / kShotFramesPerSecond));
        const double now = std::chrono::duration<double>(clock::now() - start).count();
        const double dt = f == 0 ? 1.0 / kShotFramesPerSecond : now - last;
        last = now;
        io.DisplaySize = ImVec2((float)W, (float)H);
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
        io.DeltaTime = dt > 0.0 ? (float)dt : 1.0f / kShotFramesPerSecond;

        CaliperFrameInfo fi{};
        fi.struct_size = sizeof fi;
        fi.fb_width = W;
        fi.fb_height = H;
        fi.dpi_scale = 1.0f;
        fi.time_sec = now;
        fi.delta_sec = dt;

        // A canvas has one target. A command barrier chooses this draw. Other
        // requests wait for their own view. The final file uses a complete draw.
        page_only = capture_wanted ? *capture_wanted == CaptureContent::page
                                   : !page_only && !page_requests.empty();
        auto& captures = page_only ? page_requests : window_requests;
        std::optional<PageCapture> capture;
        if (page_only) capture.emplace();
        auto* content = capture ? &*capture : nullptr;
        s.renderer->canvas_new_frame();
#if CALIPER_WITH_BUILDER
        auto* session = s.session->session();
        const auto frame = session ? session->publish_frame() : nullptr;
        auto views = workspace_events.jobs(frame ? frame->jobs : nullptr);
        // A capture has an instrument page but no live attachment.
        workspace_events.ring->publish_frame(caliper_builder::AppEvent{
            on_blueprint ? caliper_builder::AppPage::Blueprint : caliper_builder::AppPage::Instrument,
            fs::path(s.session->workspace()).filename().string(),
            on_blueprint ? blueprint_page.instrument_id() : loader.at(current).manifest.id, false, {}, {}});
#else
        auto views = workspace_events.jobs();
#endif
        tray.note_failures(views);
        tray.begin_frame(std::move(views), now);
        if (on_blueprint) {
            blueprint_page.draw(*s.session, s.renderer->name(), &tray, false, nullptr, false, content, chromeless);
            ++blueprint_frames;
        } else {
            const InstrumentPage::Result r =
                page.draw(loader, current, fi, s.renderer->name(), chromeless, &tray, content);
            alive = r.alive;
        }
        if (capture) {
            ImGui::Render();
            auto* data = ImGui::GetDrawData();
            auto* page = capture->compose(*data);
            std::swap(*data, *page);
            s.renderer->canvas_render();
            std::swap(*data, *page);
        } else {
            s.renderer->canvas_render();
        }
        ++frames;

        // The session's capture: this frame, read back as the image is, opaque.
        if (capture_wanted) {
            capture_wanted.reset();
            s.session->capture_drawn(on_blueprint, blueprint_page.changed_ui_inputs());
            std::vector<uint8_t> px((size_t)W * (size_t)H * 4);
            if (s.renderer->canvas_read_pixels(px.data(), W * 4)) {
                for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
                s.session->capture_ready((uint32_t)W, (uint32_t)H, std::move(px));
            } else {
                s.session->capture_failed(std::string("could not read the frame back from the ") +
                                          s.renderer->name() + " renderer");
            }
        }

        // Captures: this frame, read back as the image is, opaque.
        if (!captures.empty()) {
            std::vector<uint8_t> px((size_t)W * (size_t)H * 4);
            const bool read = s.renderer->canvas_read_pixels(px.data(), W * 4);
            if (read)
                for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
            for (size_t i = 0; i < captures.size(); ++i) {
                if (!read)
                    s.api->reply_error(captures[i], 500,
                                       std::string("could not read the frame back from the ") +
                                           s.renderer->name() + " renderer");
                else
                    s.api->reply_capture(captures[i], (uint32_t)W, (uint32_t)H,
                                         i + 1 == captures.size() ? std::move(px) : px);
            }
            captures.clear();
        }
    }
    const std::string shown = on_blueprint ? blueprint_page.title() : loader.at(current).manifest.id;
    if (!alive)
        return fail(shown + " was quarantined: " + loader.at(current).status_text);

    // The last frame, opaque as the window shows it.
    std::vector<uint8_t> px((size_t)W * (size_t)H * 4);
    if (!s.renderer->canvas_read_pixels(px.data(), W * 4))
        return fail("could not read the frame back from the " +
                    std::string(s.renderer->name()) + " renderer");
    for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
    std::string why;
    if (!export_write_png_atomic(out.string(), px.data(), (uint32_t)W, (uint32_t)H, &why))
        return fail("cannot write " + out.string() + (why.empty() ? "" : ": " + why));

    std::printf("wrote %s: %s at %dx%d after %d frames\n", out.string().c_str(), shown.c_str(),
                W, H, frames);
    return 0;
}

} // namespace caliper_host
