#include <iostream>
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_internal.h>   // the input events of a frame, for CALIPER_FRAME_LOG
#include <backends/imgui_impl_glfw.h>   // the backend's mouse button callback, for the UI drivers' presses
#include <implot.h>
#include <implot3d.h>

#include "app/pages/instrument_page.h"
#include "app/shell/stderr_line.h"
#include "runtime/ui/dock_layout.h"
#include "app/pages/landing_screen.h"
#include "app/pages/recent_workspaces.h"
#include "app/platform/folder_picker.h"
#ifdef __APPLE__
#include "app/platform/desktop_menu.h"
#endif
#include "app/pages/workspace_restore.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"
#include "runtime/ui/ui_recovery.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "app/api/process_start.h"
#include "app/shell/demo_workspace.h"
#include "app/builder/demo_files.h"
#include "cli/cli.h"
#include "app/platform/login_shell_env.h"
#include "protocol/caliper_codes.gen.h"
#include "protocol/env_gen.h"
#include "core/names_gen.h"
#include "app/platform/background_process.h"
#include "app/shell/desktop_settings.h"
#include "app/shell/shot.h"
#include "app/shell/stream_attach.h"
#include "runtime/instrument_host/host_services.h"
#include "runtime/embed/core_lifecycle.h"
#include "core/jobs/job_system.h"
#include "runtime/instrument_host/host_version.h"
#include "runtime/renderer/host_renderer.h"
#include "app/shell/frame_log.h"
#include "protocol/base/load_log.h"
#include "core/platform/mouse_latency.h"
#include "runtime/embed/embed_core.h"   // caliper_live_set_event_tap
#include "runtime/live/live_attach.h"
#ifdef __APPLE__
#include <sys/resource.h>
#include "runtime/live/live_net_source.h"   // parse_stream_url
#endif
#include "runtime/live/live_controls.h"
#include "runtime/live/live_ui_driver.h"
#include "runtime/live/live_views_scene.h"   // scene_view, for CALIPER_TEST_UI's blueprint page steps
#include "runtime/live/live_views_state.h"   // the views' header look
#include "runtime/live/live_scene.h"
#include "app/api/app_api.h"
#include "caliper/live_net.h"
#include "app/api/window_captures.h"
#include "app/platform/open_url.h"
#include "app/builder/app_hooks.h"
#include "app/builder/app_providers.h"
#include "app/builder/approval_cards.h"
#include "app/builder/chat_pane.h"
#include "app/builder/save_prompt.h"
#include "app/builder/blueprint_page.h"
#if CALIPER_WITH_BUILDER
#include "cli/cli_setup.h"
#include "app/builder/agent_settings.h"
#ifdef __APPLE__
#include "app/builder/builder_pane.h"
#endif
#include "app/builder/demo_open.h"
#include "app/builder/inline_chat_app.h"
#include "runtime/loading/loading_run.h"
#include "core/runner/model_runner.h"
#include <core/session/piece_commands.h>
#include <core/session/session.h>
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/stroke_evidence.h"
#include "runtime/live/live_programs.h"
#endif
#include "app/builder/blueprint_ui_driver.h"
#include "protocol/base/app_paths.h"

#include <string>
#include <string_view>
#include <vector>
#include <cstdint>
#include <cstdio>
#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <deque>
#include <optional>
#include <set>
#include <system_error>
#include <chrono>
#include <thread>
#include <utility>
#ifdef _WIN32
#include <io.h>
#endif
#include "app/alive/alive_host.h"

// SIGTERM requests normal teardown and a checkpoint flush. The hidden app also handles SIGINT.
static volatile std::sig_atomic_t g_app_stop = 0;
extern "C" void caliper_app_on_signal(int) { g_app_stop = 1; }

enum class AppPage {
    Landing,
    Instrument,
    Live,     // an attached training script's views (F4 Attach to process)
    Blueprint,     // the builder session's open blueprint (builder/blueprint_page.h)
};

#include "app/application/window_title.h"
#include "app/application/live_look.h"
#include "app/application/demo_feature_probe.h"
#include "app/application/window_input.h"

class CaliperApp {
public:
    // `instrument_dirs`: the --instruments folders, searched first. `hidden`:
    // the window is never shown (--hidden, CALIPER_HIDDEN=1), a testing aid.
    explicit CaliperApp(std::vector<std::string> instrument_dirs, bool hidden = false)
        : instrument_dirs_(std::move(instrument_dirs)), hidden_(hidden) {}

#include "app/application/startup.h"
#include "app/application/frame_loop.h"
#include "app/application/frame_log.h"
#include "app/application/workspace_start.h"
#include "app/application/workspace_session.h"
#include "app/application/api_server.h"
#include "app/application/browser_handoff.h"
#include "app/application/shutdown.h"

private:
#include "app/application/window.h"
#include "app/application/desktop_menu.h"
#include "app/application/recent_workspaces.h"
#include "app/application/workspace_open.h"
#include "app/application/workspace_paths.h"
#include "app/application/instrument_catalog.h"
#include "app/application/demo_catalog.h"
#include "app/application/demo_launch.h"
#include "app/application/instrument_launch.h"
#include "app/application/blueprint_open.h"
#include "app/application/file_drop.h"
#include "app/application/page_navigation.h"
#include "app/application/page_teardown.h"
#include "app/application/live_attachment.h"
#include "app/application/live_events.h"
#include "app/application/live_page.h"
#include "app/application/model_runner.h"
#include "app/application/connection_status.h"
#include "app/application/job_failures.h"
#include "app/application/scripted_input.h"
#include "app/application/api_calls.h"
#include "app/application/window_close.h"

    std::vector<std::string> instrument_dirs_;  // --instruments, in order
    bool hidden_ = false;                       // --hidden: the window is never shown
    caliper_host::DesktopSettings desktop_settings_;
#if !CALIPER_WITH_BUILDER
    std::string desktop_settings_note_;
#endif
    WindowPointer pointer_;
    GLFWwindow* window_ = nullptr;
    std::unique_ptr<caliper_host::HostRenderer> renderer_;
    AppPage page_ = AppPage::Landing;
    LandingScreen landing_;
    std::unique_ptr<caliper_host::InstrumentLoader> loader_ =
        std::make_unique<caliper_host::InstrumentLoader>(caliper_host::host_caps(),
                                                         caliper::app_data_path("data"));
    int active_instrument_ = -1;
    int pending_home_ = -1;   // instrument idx awaiting post-render teardown (Home)
    double last_frame_time_ = 0.0;
    caliper_host::JobsTray jobs_tray_;      // every page; failures kept until cleared
    caliper_host::InstrumentPage page_view_;  // the instrument page: bars, dock space, instrument
    bool popup_open_prev_ = false;    // a popup was open at the end of last frame
    // F4 Attach to process: the live sessions the landing lists, the one
    // attached session (hosted core) and what Activity names it by.
    caliper_live::SessionList sessions_;
    caliper_live::Attachment live_;
    caliper_live::AttachmentRunLink run_link_{live_};   // the session's run control acts through it
    std::string live_script_;
    int32_t live_pid_ = 0;
    bool pending_live_home_ = false;  // Home from the live page: the landing after render
    bool pending_detach_ = false;     // Detach on the live page: detach after render
    std::string live_url_;            // the attached stream's link (attach_stream), "" otherwise
    std::unique_ptr<caliper_host::BlueprintPage> blueprint_page_ =
        std::make_unique<caliper_host::BlueprintPage>();  // the session's open blueprint (instrument.open)
    caliper_host::AppProviders providers_;  // live views, feed channels and metrics as catalog sources
    std::unique_ptr<caliper_host::ApprovalTray> approvals_ =
        std::make_unique<caliper_host::ApprovalTray>();  // the agents' requests that wait for the person
    caliper_host::SavePrompt save_prompt_;  // "Save changes to <name>?" before the person's replacement or quit
    bool quit_confirmed_ = false;           // the person answered the close's question
    std::unique_ptr<caliper_host::ChatPane> chat_ =
        std::make_unique<caliper_host::ChatPane>();      // the side chat, on the blueprint and live pages
#if CALIPER_WITH_BUILDER
    std::unique_ptr<caliper_runner::ModelRunner> runner_;   // the managed runs (design/hosted-runs.md)
    caliper_builder::Session* runner_session_ = nullptr;    // the session that holds its run sources
    caliper_host::AgentSettings agent_settings_;   // the widget agent's settings, a popup over any page
    caliper_live::AppProgramHost program_host_;    // the open blueprint's programs in the attached script
    caliper_live::AttachmentProgramLink program_link_{live_};
    std::vector<caliper_host::BuiltInDemo> external_demos_;
    std::optional<caliper_host::BuiltInDemo> active_demo_;
    caliper_builder::blueprint::Blueprint demo_capture_;
    std::set<std::string> demo_forks_attempted_;
    std::string pending_demo_run_;
    std::string demo_launch_run_id_;
    std::optional<std::string> demo_launch_without_child_;
    bool pending_mnist_script_run_ = false;
    // The browser waits for this exact launch. An empty ID means the action has not reached the runner.
    std::optional<std::string> page_run_again_;
    bool page_run_again_failed_ = false;
    std::vector<caliper_builder::RunEntry> demo_runs_cache_;
    std::string live_managed_run_;   // existing runner ID for the current attachment
    std::string home_instrument_title_;   // last instrument shown in this workspace
    bool demo_launch_by_person_ = false;   // the launch that set pending_demo_run_ was the person's own action
    mutable caliper_host::DemoScriptCheck demo_script_check_;
    double demo_refresh_at_ = 0;
    std::vector<caliper_host::BuiltInDemo> builtin_demos_;  // discovered from shipped_examples_dir()
    std::map<std::string, DemoFeatureProbe> demo_feature_probes_;  // keyed by external runner Python path
    std::map<std::string, std::string> demo_active_pythons_;       // keyed by demo.id
    int demo_agent_revision_ = -1;                          // agent_settings_.revision() when last checked
#endif
    std::string pending_demo_instrument_;
    std::string pending_demo_launch_id_;                    // built-in demo id to launch after save prompt
    bool pending_mnist_script_launch_ = false;
    // The start screen's recent projects (pages/recent_projects.h), in
    // recent-projects.json in the app-data folder, and a folder that Open
    // Project or New Project opens as the workspace once the save prompt has
    // answered, with what opened it ("Open Project", "New Project").
    caliper_host::RecentProjects recent_projects_;
    std::unique_ptr<RecentUpdates> recent_updates_;
    caliper_host::FolderChooser folder_chooser_;   // the start screen's folder chooser (folder_picker.h)
    caliper_host::LaunchChoice launch_;            // the workspace at launch (choose_launch_workspace)
    bool demo_without_run_ = false;                // a demo reopened at launch: its run does not start
    std::string recorded_project_;      // the workspace last put on the list (or found to be a demo's)
#if CALIPER_WITH_BUILDER
    std::optional<caliper_host::StreamAttachRequest> pending_stream_;
    std::string pending_mnist_session_;
    bool stream_demo_ = false;  // the external trainer owns the run until detach
#endif
    std::string pending_project_;
    std::string pending_project_from_;
    bool demo_open_inflight_ = false;                       // demo instrument.open is queued or awaiting take_open()
    caliper_host::CommandLine cl_;          // for starting Caliper API later, for the chat
    bool api_started_here_ = false;         // the app started the API without --api (api_for())
    bool api_for_chat_ = false;             // ... and the side chat's agent uses it
    bool api_for_browser_ = false;          // ... and Open in browser gave its link out
    // The instrument an agent opened while a library instrument's page showed,
    // which that page's status bar names (note_agent_blueprint()); "" for none.
    std::string agent_blueprint_note_;

    bool pending_blueprint_home_ = false;  // Home on the blueprint page: leave after render
    std::string workspace_dir_;       // the session's workspace, whose blueprint-based instruments are listed
    std::string pending_blueprint_open_;   // a workspace blueprint-based instrument to open once the session is open
    caliper_api::CommandSource pending_blueprint_source_{"ui"};
    bool pending_mnist_script_open_ = false;   // the queued instrument.open belongs to the hidden script's initial launch
    bool mnist_script_open_inflight_ = false;  // ownership of the submitted instrument.open until its answer
    std::vector<std::vector<std::string>> pending_drops_;   // files dropped on the window, in order
    bool new_requested_ = false;      // a new blueprint waits for the session
    bool new_pending_ = false;        // its blueprint.new is in the queue
    bool drop_new_asked_ = false;     // the first pending drop asked for a new blueprint
    std::string drop_new_error_;      // why that blueprint.new failed, for the drop's refusal
    std::string pending_new_title_;
    std::string blueprint_entry_;          // the manifest id of the blueprint-based instrument the page shows, or ""
    uint64_t instruments_saved_ = 0;  // AppSession::instruments_saved() when last listed
    caliper_host::AppApi api_;        // Caliper API (--api); not running without it
    caliper_host::WindowCaptures captures_;   // the API's and the session's captures of the window's frame
    std::unique_ptr<caliper_host::AppSession> session_ =
        std::make_unique<caliper_host::AppSession>();       // the builder session of the workspace
    double live_frame_t_ = 0.0;       // start of the live page's current frame
    bool press_at_valid_ = false;     // a UI driver's press gives the pointer's place (platform_button())
    double press_at_[2] = {0.0, 0.0};
    // CALIPER_FRAME_LOG (log_frame()): the log, this frame's measured waits, and what the last
    // line said of its scene panel.
    caliper_host::FrameLog frame_log_;
    std::filesystem::path pen_dir_;
    struct FrameTimes {
        double top = 0.0, wait_ms = 0.0, poll_ms = 0.0;
        const char* wait = "none";
        std::int64_t input_ns = 0, cpu_us = -1;
        std::string phase, image, pen;
    } frame_times_;
    double last_frame_top_ = -1.0;
    unsigned long long frame_no_ = 0;
    std::string log_panel_;
    std::uint64_t log_scene_frames_ = 0;
    int autoattach_pid_ = 0;          // CALIPER_AUTOATTACH, until attached
    std::unique_ptr<caliper_live::UiDriver> ui_driver_;   // CALIPER_TEST_UI with --hidden
    std::unique_ptr<caliper_host::BlueprintUiDriver> blueprint_ui_;   // CALIPER_TEST_BLUEPRINT_UI with --hidden
    bool chromeless_ = false;         // CALIPER_CHROMELESS=1: instrument page without bars
};

int main(int argc, char** argv) {
    // The command line is read before anything opens a window.
    caliper_host::CommandLine cl = caliper_host::parse_command_line(argc, argv);
    if (!cl.error.empty()) {
        std::fprintf(stderr, "caliper: %s\n%s", cl.error.c_str(),
                     caliper_host::usage_text());
        return 2;
    }
    using Command = caliper_host::CommandLine::Command;
    if (cl.command == Command::Help) {
        std::fputs(caliper_host::usage_text(), stdout);
        return 0;
    }
#ifdef _WIN32
    // What the Windows build refuses for now (cli.h), before anything
    // starts. CALIPER_API, a setting rather than this command line's request,
    // is said to be ignored, and the app starts without the API.
    if (const char* what = caliper_host::windows_unavailable(cl)) {
        std::fprintf(stderr, "caliper: %s\n", caliper_host::windows_unavailable_message(what).c_str());
        return 1;
    }
    if (const char* v = std::getenv(caliper_env::kApi); v && std::strcmp(v, "1") == 0) {
        const std::string api_name(caliper_names::kProductHttpApiTitle);
        std::fprintf(stderr, "caliper: %s is ignored: %s\n", caliper_env::kApi,
                     caliper_host::windows_unavailable_message(api_name.c_str()).c_str());
    }
#endif
    if (cl.command == Command::Shot) {
        // The instrument page drawn into an offscreen canvas and written as a
        // PNG (shell/shot.h). No window, no GLFW, no Dock icon.
        return caliper_host::run_shot(cl);
    }
    if (cl.command != Command::Run && cl.command != Command::Dev) {
        // A subcommand runs and exits here; the app never starts, and no
        // store opens. Only install writes, and only to the user instruments
        // folder; the others create nothing in the app-data folder.
        const bool reads_instruments = cl.command == Command::List ||
                                       cl.command == Command::Check ||
                                       cl.command == Command::Install ||
                                       cl.command == Command::Build;
        caliper_host::CliContext ctx;
        ctx.caps = caliper_host::host_caps();
        ctx.sdk_version = caliper_host::host_sdk_version();
        if (reads_instruments) {
            ctx.user_dir = caliper::user_instruments_dir();
            ctx.shipped_dir = caliper::shipped_instruments_dir();
            // Read only: nothing is created in the app-data folder.
            ctx.data_root =
                (std::filesystem::path(caliper::app_data_location()) / "data").string();
        }
        ctx.instrument_path_env = std::getenv(caliper_env::kInstrumentPath);
        if (cl.command == Command::List)   // the blueprint-based instruments the app would list
            ctx.workspace_dir =
                caliper_host::workspace_choice(cl, std::getenv(caliper_env::kWorkspace), caliper::default_workspace_dir()).dir;
        ctx.exe_dir = caliper::executable_dir();   // build: the SDK may be installed beside it
        ctx.input = &std::cin;
#ifdef _WIN32
        ctx.input_is_tty = _isatty(_fileno(stdin)) != 0;
#else
        ctx.input_is_tty = ::isatty(STDIN_FILENO) != 0;
#endif
        if (cl.command == Command::Serve) {
            // Producers on this machine find the hub here (0600, removed on exit).
            const char* hub_file = std::getenv(caliper_env::kHubFile);
            ctx.hub_file = hub_file && *hub_file ? std::string(hub_file)
                                                 : caliper::app_data_path("hub.json");
        }
        return caliper_host::run_subcommand(cl, ctx, std::cout, std::cerr);
    }
    if (cl.command == Command::Dev) {
        std::error_code ec;
        if (!std::filesystem::is_directory(cl.instrument_dirs.front(), ec)) {
            std::fprintf(stderr, "caliper: not a folder: %s\n",
                         cl.instrument_dirs.front().c_str());
            return 1;
        }
    }

#ifndef _WIN32
    if (cl.url == "-") {
#ifdef __APPLE__
        if (::isatty(STDIN_FILENO)) {
            std::fputs("caliper: --url - needs a pipe or redirected stdin\n", stderr);
            return 2;
        }
        const auto invalid_link = [] {
            std::fputs("caliper: --url - needs a valid stream link on stdin\n", stderr);
            return 2;
        };
        std::string line;
        if (!std::getline(std::cin, line)) return invalid_link();
        const auto first = line.find_first_not_of(" \t");
        const auto last = line.find_last_not_of(" \t\r");
        if (last == std::string::npos || first > last ||
            std::any_of(line.begin() + first, line.begin() + last + 1,
                        [](unsigned char c) { return c < ' ' || c > '~'; }))
            return invalid_link();
        caliper_live::StreamUrl link;
        std::string error;
        // The validator can quote parts of invalid input. Keep its error private.
        if (!caliper_live::parse_stream_url(line, &link, &error)) return invalid_link();
        // Use the canonical URL so attach logs only a validated endpoint.
        cl.url = std::move(link.ws_url);
        if (!link.session.empty()) cl.url += "&session=" + link.session;
#else
        std::fputs("caliper: attaching to a stream from stdin requires macOS\n", stderr);
        return 1;
#endif
    }
#endif

    std::cout << "=== " << caliper_names::kProductAppTitle << " ===" << std::endl;

    // --hidden or CALIPER_HIDDEN=1: the real app with its window never shown,
    // a testing aid, which never uses your own app-data folder: without
    // CALIPER_DATA_DIR it stops at the first lookup (../protocol/base/app_paths.h, THE GUARD).
    const char* hidden_env = std::getenv(caliper_env::kHidden);
    const bool hidden = cl.hidden || (hidden_env && std::strcmp(hidden_env, "1") == 0);
    if (hidden) {
        static const std::string hidden_env_guard =
            std::string("the hidden app (") + caliper_env::kHidden + "=1)";
        caliper::app_data_guard(cl.hidden ? "the hidden app (--hidden)" : hidden_env_guard.c_str());
    }
    const caliper_host::LoginShellResult shell_env = caliper_host::load_login_shell_environment();
    if (shell_env.ran && !shell_env.ok) {
        std::fprintf(stderr, "caliper: login shell environment skipped (%s)\n", shell_env.error.c_str());
    }
    CaliperApp app(cl.instrument_dirs, hidden);
    app.choose_launch_workspace(cl);
    // initialize() prints its own refusal, such as the renderer's.
    if (!app.initialize()) return 1;
    void (*old_int)(int) = SIG_DFL;
    if (hidden) old_int = std::signal(SIGINT, caliper_app_on_signal);
    const auto old_term = std::signal(SIGTERM, caliper_app_on_signal);
    app.start_session(cl);
    if (caliper_host::api_wanted(cl)) app.start_api(cl);
    if (!cl.url.empty()) app.attach_at_start(cl.url);

    app.run();
    app.cleanup();
    std::signal(SIGTERM, old_term);
    if (hidden) std::signal(SIGINT, old_int);
    return 0;
}
