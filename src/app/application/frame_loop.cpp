// The frame thread drives input, draw, capture and deferred actions in order.
// CaliperApp owns the frame state and reports job failures to Activity.
#include "app/pages/page_capture.h"
#include "app/application/application.h"
#include "app/application/window_input.h"
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/blueprint_ui_driver.h"
#include "app/pages/instrument_page.h"
#include "app/pages/landing_screen.h"
#include "app/pages/recent_workspaces.h"
#include "app/platform/desktop.h"
#include "app/platform/desktop_menu.h"
#include "app/platform/desktop_menu_items.h"
#include "app/platform/folder_picker.h"
#include "app/shell/stderr_line.h"
#include "app/shell/stop_request.h"
#include "core/jobs/job_system.h"
#include "protocol/base/load_log.h"
#include "protocol/env_gen.h"
#include "runtime/instrument_host/host_services.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "runtime/live/live_ui_driver.h"
#include "runtime/renderer/host_renderer.h"
#include "runtime/ui/sternbild_theme.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <caliper/abi.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <imgui.h>
#include <imgui_internal.h>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#if CALIPER_WITH_BUILDER
#include "app/alive/alive_host.h"
#include "app/builder/chat_pane.h"
#include "app/builder/demo_open.h"
#include "app/shell/demo_workspace.h"
#include "core/blueprint/blueprint.h"
#include "core/error.h"
#include "core/platform/device_query.h"
#include "core/session/runner_commands.h"
#include "core/session/session.h"
#include "core/source_gate.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/stroke_evidence.h"
#include "runtime/interface_engine/ui_vm.h"
#include "runtime/loading/loading_run.h"
#include <caliper/embed.h>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <optional>
#endif

namespace caliper_app {

static void zoom_shortcuts(sternbild::DesktopZoom& zoom) {
    // ImGui maps Command to Ctrl on macOS. The main keyboard's plus
    // sign is Shift+Equal. Exact chords leave unmodified text and tabs alone.
    auto pressed = [](ImGuiKey key) { return ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | key); };
    if (pressed(ImGuiKey_0) || pressed(ImGuiKey_Keypad0))
        zoom.half_steps = zoom.default_steps;
    else if (pressed(ImGuiKey_Equal) || ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Equal) ||
             pressed(ImGuiKey_KeypadAdd) || pressed(ImGuiKey_KeypadEqual))
        zoom.half_steps = std::min(zoom.maximum, zoom.half_steps + 1);
    else if (pressed(ImGuiKey_Minus) || pressed(ImGuiKey_KeypadSubtract))
        zoom.half_steps = std::max(zoom.minimum, zoom.half_steps - 1);
}

// The settings window covers every page. The first launch offer appears
// only on the landing page. Both take Escape before the page below them.
bool CaliperApp::agent_settings_open() const {
#if CALIPER_WITH_BUILDER
    return agent_settings_.is_open() ||
           (page_ == AppPage::Landing && agent_settings_.has_first_launch_offer());
#else
    return false;
#endif
}

// One run owns the timing samples and the previous row of the frame log.
// A negative start time marks the first row. A negative CPU time means
// that the platform supplied no measurement.
struct CaliperApp::FrameTrace {
    struct FrameTimes {
        double top = 0.0, wait_ms = 0.0, poll_ms = 0.0;
        const char* wait = "none";
        std::int64_t input_ns = 0, cpu_us = -1;
        std::string phase, image, pen;
    } current;
    double previous_top = -1.0;
    unsigned long long number = 0;
    std::string panel;
    std::uint64_t scene_frames = 0;
};

void CaliperApp::run(const caliper_host::StopRequest& stop) {
    FrameTrace trace;
    std::unique_ptr<caliper_host::DesktopMenu> menu;
    if (!hidden_) {
        menu = std::make_unique<caliper_host::DesktopMenu>(window_,
            [this](auto action) { return desktop_menu_enabled(action); });
        if (!chromeless_) {
            using Menu = caliper_host::DesktopMenu;
            menu->target = [this] {
                Menu::Target target{page_name(), workspace_dir_, blueprint_entry_};
                if (page_ == AppPage::Blueprint) {
                    target.push_back(blueprint_page_->focused_panel());
                    target.push_back(blueprint_page_->selection_json());
                }
                if (page_ == AppPage::Landing && live_.attached())
                    target.push_back(live_.status().session);
                return target;
            };
            menu->unbound = [this](Menu::Action action) {
                switch (action) {
                case caliper_host::desktop_menu::open_workspace.action: landing_.request_open_project(); break;
                case caliper_host::desktop_menu::new_instrument.action: request_new_instrument(); break;
                case caliper_host::desktop_menu::attach_run.action: landing_.request_sessions(); break;
                case caliper_host::desktop_menu::live_page.action: landing_.request_live_page(); break;
                default: break;
                }
            };
        }
    }
    // Dev hook: CALIPER_EXIT_AFTER=<seconds> requests a NORMAL window
    // close after N seconds — exercising the full teardown path
    // (on_cleanup, dlclose policy, renderer/context destruction) that
    // aliveness kill-checks skip. Clean-exit regressions hide there.
    double exit_after = 0.0;
    if (const char* ea = std::getenv(caliper_env::kExitAfter))
        exit_after = std::atof(ea);
    const double t0 = glfwGetTime();
    std::optional<caliper_host::PageCapture> capture;

    for (;;) {
        if (exit_after > 0.0 && glfwGetTime() - t0 >= exit_after)
            glfwSetWindowShouldClose(window_, GLFW_TRUE);
        if (stop.requested()) glfwSetWindowShouldClose(window_, GLFW_TRUE);
        if (glfwWindowShouldClose(window_)) {
            session_->begin_close({caliper_builder::EndReason::shutdown, "Caliper App closed."});
            if (session_->closed() && !loader_->close_processes_for_quit() && !recent_updates_pending()) break;
        } else if (next_workspace_ && session_->closed()) {
            auto open = std::exchange(next_workspace_, {});
            open();
        }
        if (hidden_) {
            // A safety net: nothing in the app shows the window, but a
            // window that became visible is hidden again at once.
            if (glfwGetWindowAttrib(window_, GLFW_VISIBLE)) {
                glfwHideWindow(window_);
                caliper_host::StderrLine() << "[hidden] the window became visible and was hidden again";
            }
        }
        if (frame_log_.on()) {
            trace.current = FrameTrace::FrameTimes{};
            trace.current.top = frame_log_.now_ms();
        }
        // No display paces the frames of a hidden or occluded window.
        const bool live = page_ == AppPage::Live;
        if (live || hidden_ || renderer_->frame_waits().occluded == 1) {
            wait_for_frame_tick();
            if (frame_log_.on()) {
                trace.current.wait_ms = frame_log_.now_ms() - trace.current.top;
                trace.current.wait = hidden_ ? "hidden_window_tick" : live ? "live_page_tick" : "occluded_window_tick";
            }
        }
        // An attached session: claim and apply the newest completed
        // snapshot of every view before the frame draws them (the live
        // core's order: poll, then frame). Never waits on the script. The
        // attachment lasts across every page until Detach, so it is
        // polled on every page, for the catalog's live sources.
        if (live_.attached()) live_.poll();
        if (autoattach_pid_ > 0 && page_ == AppPage::Landing) autoattach();
        note_live_events();
        note_control_lines();

        // Caliper API (--api) and the builder session's commands: the
        // calls that read or change the app run here, between frames, as
        // CALIPER_AUTOLAUNCH launches. A capture arms the read-back of the
        // frame drawn next (window_captures.h).
        loader_->poll_processes();
        if (api_.running()) serve_api();
        session_->frame();
        // Accept a replacement after the command drain. The catalog must publish the new views
        // before a page snapshot can read the new run's history.
        if (live_.opening_stream()) {
#if CALIPER_WITH_BUILDER
            if (session_->ready_for_stream())
#endif
                live_.poll_stream();
        }
#if CALIPER_WITH_BUILDER
        if (demo_run_request_.valid() && demo_run_request_.wait_for(std::chrono::seconds::zero()) == std::future_status::ready) {
            const auto result = demo_run_request_.get();
            if (!result.ok && active_demo_) landing_.log("run failed", active_demo_->title, result.error.message);
            if (page_run_ && page_run_->empty()) {
                page_run_.reset();
                const std::string none = "The run did not start.";
                page_run_failure_ = {result.ok ? none : result.error.message, none};
            }
        }
        if (pending_stream_ && !pending_stream_->link.empty() && session_->ready_for_stream()) {
            auto request = std::move(*pending_stream_);
            pending_stream_.reset();
            attach_stream_now(std::move(request));
        }
        for (auto& [_, probe] : demo_python_.probes) probe.frame();
        if (!builtin_demos_.empty() && agent_settings_.revision() != demo_python_.revision) {
            refresh_demo_python_state();
        }
        if (page_ == AppPage::Landing && glfwGetTime() >= demo_refresh_at_) {
            demo_refresh_at_ = glfwGetTime() + 2.0;
            const auto previous = caliper_host::installed_demo_instrument_dirs(external_demos_);
            refresh_external_demos();
            if (previous != caliper_host::installed_demo_instrument_dirs(external_demos_)) {
                loader_->close_all();
                scan_instruments();
                landing_.select(-1);
            }
        }
        frame_runner();
        providers_.frame(*session_, live_, program_host_);
        // GPU programs (design/gpu-programs.md, Attachment): the attached
        // script's programs follow the open blueprint's, and its PROGRAM_STATE
        // becomes program.status and the program events.
        // The session also gives the params' values and the operators' input shapes.
        providers_.refresh_retention(program_host_);
        program_host_.pump(program_link_, session_->session());
#endif
#if CALIPER_WITH_BUILDER
        if (!pending_mnist_session_.empty()) {
            // A save prompt can outlive the selection on the Live page.
            if (page_ == AppPage::Live && pending_mnist_session_ == live_.status().session &&
                can_open_live_mnist()) {
                const auto url = caliper_host::session_link(live_url_, pending_mnist_session_);
                if (!url.empty()) launch_builtin_demo_now("mnist", "class_separation", url);
            }
            pending_mnist_session_.clear();
        }
#endif
        if (!pending_demo_launch_id_.empty()) {
            const std::string demo_id = std::move(pending_demo_launch_id_);
            pending_demo_launch_id_.clear();
            const std::string instrument = std::move(pending_demo_instrument_);
            pending_demo_instrument_.clear();
            const bool mnist_script = std::exchange(pending_mnist_script_launch_, false);
            launch_builtin_demo_now(demo_id, instrument, {}, mnist_script);
        }
        if (!pending_project_.empty()) {
            const std::string folder = std::move(pending_project_);
            pending_project_.clear();
            open_project_now(folder, pending_project_from_);
        }
        // The app opens the default workspace only when something first
        // needs it; it goes on the recent list then.
        if (recorded_project_ != workspace_dir_ && session_->session()) remember_project(workspace_dir_);
        poll_recent_updates();
        save_prompt_.frame(*session_);   // "Save changes to <name>?" and what waits on it
#if CALIPER_WITH_BUILDER
        // The same note in the instrument's status bar while the demo is open and no run is attached.
        blueprint_page_->set_status_note(
            active_demo_ ? demo_script_check_.notice(*active_demo_, workspace_dir_, live_.attached()) : std::string(),
            active_demo_ ? caliper_host::DemoScriptCheck::notice_title(*active_demo_) : std::string());
        if (runner_) {
            if (auto fresh = runner_->try_list()) demo_runs_cache_ = std::move(*fresh);
        } else {
            demo_runs_cache_.clear();
        }
        // A run that a command started has no press here. While the windows show no live run, they wait for it as for
        // a run of the press, thus the reason of an earlier failure goes.
        const auto newest = std::find_if(demo_runs_cache_.rbegin(), demo_runs_cache_.rend(),
                                         [](const auto& run) { return run.managed; });
        if (newest != demo_runs_cache_.rend() && newest->id != newest_run_) {
            newest_run_ = newest->id;
            if (!live_.attached() && (!page_run_ || !page_run_->empty())) {
                page_run_ = newest_run_;
                page_run_failure_.reset();
            }
        }
        // The run control of the built-in demo in the page bar: "Run" for its first run, "Run Again" after a run
        // ended (GitHub Actions' Run workflow and Re-run, #302 and #404), and "Stop" while a run of the app is live.
        using RunChoice = caliper_host::DemoRunChoice;
        const auto run_choice =
            active_demo_ && !stream_demo_ && runner_ && session_->session() &&
            pending_demo_launch_id_.empty() && !page_run_ &&
            !demo_open_inflight_ && pending_blueprint_open_.empty()
                ? caliper_host::demo_run_choice(*active_demo_, workspace_dir_, demo_runs_cache_, demo_script_check_)
                : RunChoice::none;
        if (run_choice != RunChoice::none) {
            blueprint_page_->set_run_control([this] {
                if (!active_demo_ || page_run_) return;
                page_run_.emplace();
                page_run_failure_.reset();
                if (auto* s = session_->session())
                    s->set_page_run_transition(caliper_builder::Session::PageRunTransition::starting);
                pending_mnist_script_run_ = active_demo_->id == "mnist" && active_demo_->demo_dir.empty() &&
                    blueprint_ui_ && blueprint_ui_->take_mnist_launch(caliper_host::BlueprintUiDriver::MnistLaunch::run);
            }, run_choice == RunChoice::again);
        } else {
            blueprint_page_->set_run_control({}, false);
        }
        const caliper_builder::PageStop run_stop = caliper_builder::run_to_stop(demo_runs_cache_);
        blueprint_page_->set_run_stop(run_stop, [this, run = run_stop.run] {
            caliper_builder::CommandInvocation stop;
            stop.name = "run.stop";
            stop.args = {{"run", run}};
            stop.origin = caliper_builder::CommandOrigin::ui;
            if (auto* s = session_->session()) s->queue().submit(std::move(stop));
        });
#endif
        note_blueprint_instruments();
        note_drops();
        if (frame_log_.on() && !pen_dir_.empty() && blueprint_ui_ && !blueprint_ui_->pen_phase().empty()) {
            trace.current.phase = blueprint_ui_->pen_phase();
            trace.current.image = "pen-" + std::to_string(trace.number + 1) + ".bgra";
            renderer_->trace_window_frame(trace.number + 1, (pen_dir_ / trace.current.image).string());
        }
        captures_.before_frame(*renderer_, [this](uint64_t t, int status, const std::string& why) {
            capture_error(t, status, why);
        }, [&capture] { return capture->compose(*ImGui::GetDrawData()); }, [this] {
            // The GPU can finish on a later frame. Its panel phases belong to this draw.
            if (captures_.serves(caliper_host::AppSession::kCaptureTicket))
                session_->capture_drawn(page_ == AppPage::Blueprint);
        });
        capture.reset();
        if (captures_.page_only()) capture.emplace();
        auto* page_capture = capture ? &*capture : nullptr;

        renderer_->new_frame_with_input([&] {
            // The drawable wait must finish before callbacks queue this frame's input.
            const double poll0 = frame_log_.on() ? frame_log_.now_ms() : 0.0;
            if (!hidden_) pointer_.before_poll(ImGui::GetIO());
            glfwPollEvents();
            if (frame_log_.on()) trace.current.poll_ms = frame_log_.now_ms() - poll0;
            if (menu) {
                // A saved frame keeps the full page area of a hidden window.
                menu->capturing = captures_.pending() != 0;
                menu->dispatch();
            }
            // Hidden tests supply input at the same point as native callbacks.
            if (frame_log_.on() && !trace.current.phase.empty()) {
                trace.current.cpu_us = caliper_host::process_cpu_us();
                trace.current.input_ns = caliper_load::now();
            }
            if (ui_driver_) feed_ui_driver();
            if (blueprint_ui_) feed_blueprint_ui();
        });
        auto zoom = desktop_settings_.zoom();
        zoom_shortcuts(zoom);
        if (!popup_open_prev_ && !save_prompt_.waiting() &&
            ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_W))
            request_window_close();
        desktop_settings_.set_zoom(zoom);
#if !CALIPER_WITH_BUILDER
        if (const auto& note = desktop_settings_.note(); note != desktop_settings_note_) {
            desktop_settings_note_ = note;
            landing_.log(note.empty() ? "settings ready" : "settings error", "settings.json", note);
        }
#endif
        int dw, dh;
        glfwGetFramebufferSize(window_, &dw, &dh);
#if CALIPER_WITH_BUILDER
        agent_settings_.read_keys();
        const bool mnist_project = active_demo_ && active_demo_->id == "mnist" && active_demo_->demo_dir.empty();
        const auto demo_run = [&](const caliper_builder::RunEntry& run) {
            return mnist_project && run.managed && run.script == active_demo_->run_script &&
                   run.args == active_demo_->run_args;
        };
        const bool managed_mnist = !live_managed_run_.empty() &&
            std::any_of(demo_runs_cache_.begin(), demo_runs_cache_.end(), [&](const auto& run) {
                return run.id == live_managed_run_ && demo_run(run);
            });
        const bool mnist_attachment = mnist_project && live_.attached() && (stream_demo_ || managed_mnist);
        const auto latest_demo_run = std::find_if(demo_runs_cache_.rbegin(), demo_runs_cache_.rend(), demo_run);
        const bool starting_demo = !stream_demo_ && latest_demo_run != demo_runs_cache_.rend() &&
            latest_demo_run->state == "starting" && latest_demo_run->id != live_managed_run_;
        // The connection and the history of the workspace hold no run whose state or data the page shows instead.
        const bool demo_not_started = run_choice == RunChoice::first && !page_run_failure_ && !live_.attached() &&
            session_->session()->history().run().empty();
        if (auto* s = session_->session()) {
            if (page_run_ && !page_run_->empty()) {
                const auto& id = *page_run_;
                const auto entry = std::find_if(demo_runs_cache_.begin(), demo_runs_cache_.end(),
                    [&](const auto& run) { return run.id == id; });
                if (entry != demo_runs_cache_.end() &&
                    (entry->state == "failed" || entry->state == "exited" || entry->state == "stopped")) {
                    page_run_.reset();
                    page_run_failure_ = entry->state == "failed" ? caliper_builder::run_failure(*entry)
                                                                 : caliper_builder::RunFailure{};
                } else if (live_.attached() && live_managed_run_ == id && s->history().run() == id) {
                    page_run_.reset();
                }
            }
        }
        // The reason of a failure: of the run that the person asked for, else of the attached run whose script failed.
        std::string failure = page_run_failure_ ? page_run_failure_->app : std::string();
        if (!page_run_failure_)
            for (const auto& run : demo_runs_cache_)
                if (run.id == live_managed_run_ && run.state == "failed")
                    failure = caliper_builder::run_failure(run).app;
        const char* demo_state = starting_demo ? "starting" : demo_not_started ? caliper::kRunNotStarted
            : !page_run_failure_ ? "" : failure.empty() ? "exited" : "failed";
        caliper_host::LoadingRun run_frame(session_->run_control(), live_, mnist_project, mnist_attachment,
                                           demo_state, std::move(failure), &step_rate_);
        // The providers copied the data of this frame. A command of the next frame that publishes before them has this
        // data and what follows from it here: the marks of the tabs and the late panels.
        sync_alive_host();
        std::shared_ptr<const caliper_builder::FrameSnapshot> window_frame;
        if (auto* s = session_->session()) {
            using Transition = caliper_builder::Session::PageRunTransition;
            // Opening an instrument can reuse the attached run or start no child.
            // Only a run transition supersedes the snapshot's run state.
            const auto* readout = caliper_host::LoadingRun::readout();
            s->set_page_run_transition(page_run_ || starting_demo ? Transition::starting
                : demo_not_started ? Transition::not_started
                : page_run_failure_ ? Transition::failed : Transition::none,
                page_run_failure_ ? page_run_failure_->shared : std::string(),
                readout ? std::optional(*readout) : std::nullopt);
            const bool page_drawn = page_ == AppPage::Blueprint;
            caliper_builder::PageProject project;
            project.link = caliper_alive::host_link_status();
            project.agent = caliper_alive::host_agent_status();
            project.tabs_busy = blueprint_page_->tabs_busy(save_prompt_);
            project.save = save_prompt_.question();
            if (run_choice != RunChoice::none)
                project.run = {active_demo_->run_script, active_demo_->run_args, run_choice == RunChoice::again};
            project.stop = run_stop;
            save_prompt_.instruments.mark_tabs(*session_, page_drawn, std::move(project));
            s->set_late_panels(caliper_alive::host_late_panels());
            s->set_app_evaluates(page_drawn && blueprint_page_->draws_panels());
            // The ink has the pen input that the last frame painted, thus the next snapshot has each input only one time.
            s->set_page_ink(page_drawn ? blueprint_page_->page_ink() : std::nullopt);
            // Publish after the catalog and run transition. Audio playback supplies its own clock.
            // Play goes on while a window shows an instrument: the app window or one of the browser session.
            s->keep_browser_windows(api_.browser_connection());
            const bool shows = page_drawn || s->has_browser_window();
            const bool play = shows && !blueprint_page_->audio_playing();
            window_frame = s->publish_frame(play ? ImGui::GetIO().DeltaTime : 0);
            if (window_frame && window_frame->page) run_frame.show_step_of(window_frame->page->readout);
        }

        // Publish the complete navigation state after the drain and
        // deferred actions, at the same boundary as the visible frame.
        std::string instrument;
        if (page_ == AppPage::Instrument && active_instrument_ >= 0)
            instrument = loader_->at(active_instrument_).manifest.id;
        else if (page_ == AppPage::Blueprint)
            instrument = blueprint_page_->instrument_id();
        const bool attached = live_.attached();
        workspace_events_.ring->publish_frame(caliper_builder::AppEvent{page_, project_name(), std::move(instrument), attached,
            attached ? live_.status().session : std::string(), attached ? live_managed_run_ : std::string()});
#endif

        approvals_->frame(session_->session(), false, glfwGetTime());
        chat_->frame(*session_);   // The agent and the tray see the same decisions.

        // Jobs tray (§7.5), on every page while a job runs or a failure
        // is kept (pages/instrument_page.h): this frame's jobs and whether
        // its strip is open. Each page draws the strip between its status
        // bar and its dock space, so the dock space ends above it.
        // Failures are kept until cleared, see note_failed_jobs.
        {
#if CALIPER_WITH_BUILDER
            auto views = workspace_events_.jobs(window_frame ? window_frame->jobs : nullptr);
#else
            auto views = workspace_events_.jobs();
#endif
            note_failed_jobs(views);
            jobs_tray_.begin_frame(std::move(views), glfwGetTime());
        }
        show_alive_host();

        const bool draw_live_ui = ui_driver_ && (page_ == AppPage::Live || ui_driver_->press_step() ||
                                                (page_ == AppPage::Blueprint && ui_driver_->blueprint_step()));
        if (blueprint_ui_)
            blueprint_ui_->begin_draw(page_name(), *session_);

        if (page_ == AppPage::Landing) {
            // The workstation home, identical on every backend. It reads
            // loader_ live each frame, so statuses are always fresh.
            LandingScreen::Context ctx;
            ctx.loader = loader_.get();
            ctx.stop_instrument = [this](const std::string& id) { session_->request_instrument_stop(id); };
            ctx.renderer_name = renderer_->name();
            ctx.launch = [this](int i) { launch_from_landing(i); };
            ctx.restart = [this](int i) { restart_instrument(i); };
            ctx.sessions = &sessions_;
            ctx.attach = [this](const std::string& s) { attach_session(s); };
            ctx.running_jobs = jobs_tray_.running_count();
            ctx.after_bars = [this] { jobs_tray_.draw(); };
            ctx.attach_url = [this](const std::string& u) { attach_stream(u); };
            // The attached session, which the command bar shows with F5
            // Live page, the way back to it.
            LandingScreen::LiveSession live_row;
            if (live_.attached()) {
                live_row.session = live_.status().session;
                live_row.script = live_script_;
                live_row.ended = !live_.status().alive && !live_.status().pending;
                live_row.lost = live_.status().lost;
                ctx.live = &live_row;
                ctx.show_live = [this] { show_live_page(); };
            }
#if CALIPER_WITH_BUILDER
            LandingScreen::RunPreview run_preview;
            // Detach leaves the last run selected in the workspace history. A newer
            // entry can belong to a different run, even with the same script.
            std::string retained_run;
            if (!ctx.live && !starting_demo && !demo_runs_cache_.empty() && window_frame)
                retained_run = window_frame->graph->run;
            const auto newest = std::find_if(demo_runs_cache_.rbegin(), demo_runs_cache_.rend(), [&](const auto& run) {
                if (!run.managed) return false;
                if (ctx.live) return run.id == live_managed_run_;
                return retained_run.empty() || run.id == retained_run;
            });
            const caliper_builder::RunEntry* workspace_run = starting_demo ? &*latest_demo_run
                : newest == demo_runs_cache_.rend() ? nullptr : &*newest;
            if (workspace_run || ctx.live) {
                const bool terminal = workspace_run && (workspace_run->state == "finished" ||
                    workspace_run->state == "failed" || workspace_run->state == "stopped" ||
                    workspace_run->state == "exited");
                if (workspace_run) {
                    run_preview.id = workspace_run->id;
                    run_preview.script = workspace_run->script;
                    run_preview.state = workspace_run->state;
                    run_preview.step = workspace_run->step;
                    run_preview.workspace = project_name();
                    run_preview.detached = !ctx.live && workspace_run->state != "starting";
                    // A detached workspace can still show the selected run's retained views.
                    if (ctx.live || starting_demo || (terminal && workspace_run->id == retained_run)) {
                        if (!run_preview.detached) run_preview.instrument = home_instrument_title_;
                        ctx.reopen_run_workspace = [this] { show_open_workspace(); };
                    } else if (workspace_run->state == "running" || workspace_run->state == "paused") {
                        // Only a click requests the switch. The normal runner frame opens the live page.
                        ctx.connect_run = [this, id = workspace_run->id] {
                            if (!runner_ || live_.attached()) return;
                            if (const auto error = runner_->show_run(id)) landing_.log("attach failed", id, error.message);
                        };
                    }
                } else {
                    run_preview.script = live_.status().script;
                    if (mnist_attachment && stream_demo_) {
                        run_preview.workspace = project_name();
                        run_preview.instrument = home_instrument_title_;
                        ctx.reopen_run_workspace = [this] { show_open_workspace(); };
                    }
                }
                if (const auto* current = caliper_host::LoadingRun::readout()) {
                    // An ended run keeps the state of the runner's list. The page can show the failure of a later run.
                    if (!terminal || (current->state != "exited" && current->state != "failed"))
                        run_preview.state = current->state;
                    if (current->step && *current->step >= 0)
                        run_preview.step = static_cast<std::uint64_t>(*current->step);
                    auto sample = [](const std::optional<caliper_builder::RunSample>& source)
                        -> std::optional<LandingScreen::RunPreview::Sample> {
                        if (!source) return std::nullopt;
                        LandingScreen::RunPreview::Sample result{source->value, {}};
                        if (source->step && *source->step >= 0)
                            result.step = static_cast<std::uint64_t>(*source->step);
                        return result;
                    };
                    run_preview.accuracy = sample(current->accuracy);
                    run_preview.loss = sample(current->loss);
                }
                ctx.run_preview = &run_preview;
            }
#endif
            ctx.blueprint_facts = [](const caliper_host::InstrumentEntry& e, BlueprintInstrumentFacts* f) {
                return caliper_host::BlueprintPage::facts(e.blueprint_path, f);
            };
            ctx.shown_path = [this](const std::string& p) { return workspace_relative(p); };
            // Projects: the recent projects, the open one, and Open
            // Project, New Project and Remove from Recent Projects.
            ctx.recent = &recent_projects_.projects();
            ctx.recent_revision = recent_projects_.revision();
            ctx.open_project = demo_workspace(workspace_dir_) ? std::string() : workspace_dir_;
            ctx.open_project_folder = [this](const std::string& folder) { request_project(folder, "Open Project"); };
            // New Project: the form's checks at Create, then "Save changes?"
            // before anything is made, so Cancel leaves no folder; the
            // folder is made when the open goes on.
            ctx.new_project = [this](const std::string& name, const std::string& location, std::string* why) {
                std::string folder;
                if (!caliper_host::check_project_folder(name, location, &folder, why)) return false;
                save_prompt_.ask("open " + name, [this, name, location] {
                    std::string made, why_not;
                    if (!caliper_host::create_project_folder(name, location, &made, &why_not)) {
                        landing_.log("project not made", name, why_not);
                        return;
                    }
                    landing_.log("new project", home_relative(made));
                    pending_project_ = made;
                    pending_project_from_ = "New Project";
                });
                return true;
            };
            ctx.remove_recent = [this](const std::string& folder) {
                queue_recent_update(folder, 0, true);
            };
            // Open Project and New Project's Browse: the platform's folder
            // chooser (NSOpenPanel on macOS; a hidden app's request waits
            // for the driver), else the in-app dialog.
            if (!folder_chooser_) folder_chooser_ = caliper_host::native_folder_chooser(window_, hidden_);
            ctx.choose_folder = folder_chooser_;
            ctx.show_in_finder = caliper_host::folder_reveal(hidden_, [this](const std::string& folder) {
                landing_.log("show in finder", home_relative(folder));
            });
#if CALIPER_WITH_BUILDER
            save_prompt_.instruments.bind(ctx, *session_, save_prompt_);
            ctx.agent_settings = [this] { agent_settings_.set_open(true); };
            if (!builtin_demos_.empty() || !external_demos_.empty()) {
                ctx.demos = build_landing_demos();
                ctx.launch_demo = [this](const std::string& id) {
                    const bool mnist_script = id == "mnist" && blueprint_ui_ &&
                        blueprint_ui_->take_mnist_launch(caliper_host::BlueprintUiDriver::MnistLaunch::open);
                    request_launch_demo(id, {}, mnist_script);
                };
                ctx.update_demo = [this](const std::string& id) {
                    agent_settings_.set_open(true);
                    agent_settings_.update_demo(id);
                };
                ctx.install_feature = [this](const std::string& feat) { request_install_feature(feat); };
            }
#endif
            landing_.draw(ctx);
        } else if (page_ == AppPage::Live) {
            draw_live_page(page_capture);
        } else if (page_ == AppPage::Blueprint) {
            // Home goes back to the landing after the frame is rendered.
            bool go_back = false;
            // Dev hook: CALIPER_HOME_AFTER=<sec>, as on the other pages:
            // Home once, N sec after the blueprint page opened.
            if (const char* ha = std::getenv(caliper_env::kHomeAfter)) {
                static double page_t0 = -1.0;
                static bool fired = false;   // once: a blueprint page opened later stays
                if (page_t0 < 0) page_t0 = glfwGetTime();
                if (!fired && glfwGetTime() - page_t0 >= std::atof(ha)) go_back = fired = true;
            }
            if (blueprint_page_->draw(*session_, renderer_->name(), &jobs_tray_, blueprint_escape_pressed(),
                                      &save_prompt_, popup_open_prev_, page_capture).home || go_back)
                pending_blueprint_home_ = true;
        } else if (page_ == AppPage::Instrument) {
            // The chromeless page has no Home button. A running instrument
            // can still reserve Escape for its own interaction.
            const auto* process = loader_->at(active_instrument_).process.get();
            bool go_back = chromeless_ && (!process || !process->captures_escape()) && blueprint_escape_pressed();

            // Dev hook: CALIPER_HOME_AFTER=<sec> forces Home once, N sec
            // after the instrument page opened — reproduces "click Home
            // during training" headlessly (for the SIGSEGV repro).
            if (const char* ha = std::getenv(caliper_env::kHomeAfter)) {
                static double page_t0 = -1.0;
                static bool fired = false;   // once: an instrument page opened later stays
                if (page_t0 < 0) page_t0 = glfwGetTime();
                if (!fired && glfwGetTime() - page_t0 >= std::atof(ha)) go_back = fired = true;
            }

            double now = glfwGetTime();
            CaliperFrameInfo fi{};
            fi.struct_size = sizeof fi;
            fi.fb_width = dw; fi.fb_height = dh;              // physical px
            fi.dpi_scale = ImGui::GetIO().DisplayFramebufferScale.x;
            fi.time_sec = now;
            fi.delta_sec = now - last_frame_time_;
            last_frame_time_ = now;

            // The page bar and the status bar (unless CALIPER_CHROMELESS=1),
            // the dock space, docking by role and the instrument's frame
            // (pages/instrument_page.h, which `caliper shot` draws too).
            const caliper_host::InstrumentPage::Result page = page_view_.draw(
                *loader_, active_instrument_, fi, renderer_->name(), chromeless_,
                &jobs_tray_, page_capture);
            if (blueprint_ui_)
                for (const auto& [name, rect] : page.items) blueprint_ui_->remember_page_item(name, rect);
            if (page.home) go_back = true;

            if (!page.alive) {            // quarantined mid-frame
                go_back = true;
                // A failed job that caused it goes in Activity first.
                note_failed_jobs(workspace_events_.jobs());
                const auto& a = loader_->at(active_instrument_);
                landing_.log(caliper_host::instrument_status_word(a.status), a.manifest.name, a.status_text);
            }

            // Teardown is DEFERRED to after render() (see below): the
            // instrument's draw list THIS frame may reference bridge
            // textures, and releasing them in cleanup() before the Metal
            // render pass consumes that draw list is a use-after-free
            // (objc_retain on a freed MTLTexture). We only flag it here;
            // the instrument keeps drawing valid textures through this
            // frame's render.
            if (go_back) pending_home_ = true;
        }

        bool opening_project = !pending_demo_launch_id_.empty();
#if CALIPER_WITH_BUILDER
        opening_project |= active_demo_ && session_->opening();
#endif
        blueprint_page_->draw_opening(opening_project,
                                      demo_open_inflight_ || (!pending_blueprint_open_.empty() && pending_blueprint_source_.origin == "ui"),
                                      pending_blueprint_open_);

        // "Save changes to <name>?" over whatever page is shown, while open.
        save_prompt_.draw();
#if CALIPER_WITH_BUILDER
        save_prompt_.instruments.draw(*session_);
#endif

#if CALIPER_WITH_BUILDER
        // Draw the same settings surface that takes input on this page.
        agent_settings_.frame();
        if (agent_settings_open()) {
            const ImGuiViewport* vp = ImGui::GetMainViewport();
            if (agent_settings_.is_open()) {
                agent_settings_.draw(vp->WorkPos.x, vp->WorkPos.y, vp->WorkSize.x, vp->WorkSize.y,
                                     caliper_host::house_blueprint_look());
            } else {
                agent_settings_.draw_first_launch(vp->WorkPos.x, vp->WorkPos.y, vp->WorkSize.x, vp->WorkSize.y,
                                                  caliper_host::house_blueprint_look());
            }
        }
        if (active_demo_ && runner_ && session_->session()) {
            session_->session()->history().retain_programs(demo_capture_.programs);
            if (page_run_ && page_run_->empty() && !demo_run_request_.valid()) {
                // The person pressed the run control during this draw. No card comes up, because the press is
                // the person's own and the script is the shipped one. The command queue starts the run, and
                // the proof keeps the script and the arguments of the press.
                const bool mnist_script = std::exchange(pending_mnist_script_run_, false);
                demo_run_request_ = session_->session()->submit_window_action(
                    caliper_builder::Session::WindowAction::run,
                    [this, proof = caliper_host::demo_run_proof(*active_demo_, workspace_dir_), mnist_script] {
                        if (!active_demo_ || !runner_ || stream_demo_ || !page_run_) return caliper_builder::Error{};
                        std::string error, started;
                        caliper_host::start_demo_run(*active_demo_, workspace_dir_, *runner_, proof, &error, &started,
                                                     &*page_run_);
                        if (started.empty()) demo_launch_without_child_ = error;
                        else demo_launch_run_id_ = std::move(started);
                        if (error.empty()) return caliper_builder::Error{};
                        if (mnist_script && blueprint_ui_) blueprint_ui_->mnist_launch_refused();
                        return caliper_builder::Error(caliper_builder::kRunStartFailed, error);
                    });
            }
            if (!stream_demo_) {
                const auto error = caliper_host::advance_demo_forks(*active_demo_, *runner_, demo_forks_attempted_);
                if (!error.empty()) landing_.log("demo fork failed", active_demo_->title, error);
            }
        }
#endif

        if (page_ == AppPage::Blueprint && !pending_blueprint_home_)
            blueprint_page_->finish_tab_input(*session_, save_prompt_);

        // Sampled after every window of the frame: next frame's Esc test
        // needs to know a popup was open before NewFrame() closed it.
        popup_open_prev_ = ImGui::IsPopupOpen(
            nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);

        renderer_->render(dw, dh);
#if CALIPER_WITH_BUILDER
        if (frame_log_.on() && !trace.current.phase.empty())
            trace.current.pen = pen_frame(trace, window_frame ? window_frame->page.get() : nullptr,
                                          dw, dh, caliper_load::now());
#endif
        // The live camera can consume deferred motion during the draw.
        if (!hidden_) pointer_.after_frame(*ImGui::GetCurrentContext());

        // The captures: a read-back that has finished on the GPU answers
        // its calls; one still copying is picked up by a later frame. A
        // call that no frame has drawn waits again.
        const auto undrawn = captures_.after_frame(
            *renderer_,
            [this](uint64_t t, uint32_t w, uint32_t h, std::vector<uint8_t> rgba) {
                if (t == caliper_host::AppSession::kCaptureTicket) session_->capture_ready(w, h, std::move(rgba));
                else if (t == caliper_host::BlueprintUiDriver::kShotTicket) { if (blueprint_ui_) blueprint_ui_->write_shot(w, h, rgba); }
                else api_.reply_capture(t, w, h, std::move(rgba));
            },
            [this](uint64_t t, int status, const std::string& why) { capture_error(t, status, why); });
        for (const uint64_t t : undrawn) api_.return_capture(t);

        // The next input pass must see this draw before a deferred action
        // or the next drain can change the page or its session.
        if (draw_live_ui) ui_driver_->finish_draw(live_.core(), live_.controls(), page_name(), open_work());
        if (blueprint_ui_) record_blueprint_ui();

        // Deferred Home and Detach of the live page, for the same
        // reason as the instrument teardown below: the views' textures and
        // imports are released only after the frame that drew them has
        // been rendered.
        if (pending_live_home_) {
            pending_live_home_ = false;
            session_->request_page(AppPage::Landing, [this] {
                if (page_ == AppPage::Live) leave_live_page();
            });
        }
        if (pending_detach_) {
            pending_detach_ = false;
            session_->request_detach(live_.status().session);
        }
        // The blueprint page's textures go after the frame that drew them too.
        if (pending_blueprint_home_) {
            pending_blueprint_home_ = false;
            leave_blueprint_page();
        }

        // Deferred instrument teardown — runs ONLY after this frame's draw
        // list has been rendered, so no just-released bridge texture is
        // still referenced by the Metal pass (leave_instrument_page gives
        // the order).
        if (pending_home_ && leave_instrument_page()) {
            auto next = std::exchange(after_home_, {});
            if (next && !next_workspace_ && !glfwWindowShouldClose(window_)) next();
        }
        log_frame(trace);
    }
}

#if CALIPER_WITH_BUILDER
// Only the input of an installed replay identifies what this draw used.
// The worker and the catalog can already contain a different evaluation.
std::string CaliperApp::pen_frame(const FrameTrace& trace, const caliper_builder::PageFrame* page,
                                  int width, int height, std::int64_t submit_ns) {
    using nlohmann::json;
    const auto scale = ImGui::GetIO().DisplayFramebufferScale;
    json row = {{"phase", trace.current.phase}, {"image", trace.current.image}, {"size", {width, height}},
                {"scale", {scale.x, scale.y}}, {"input_ns", trace.current.input_ns}, {"submit_ns", submit_ns},
                {"cpu_us", trace.current.cpu_us}, {"events", json::array()}, {"panels", json::object()}};
    for (const ImGuiInputEvent& event : ImGui::GetCurrentContext()->InputEventsTrail) {
        if (event.Type == ImGuiInputEventType_MousePos)
            row["events"].push_back({"move", event.MousePos.PosX, event.MousePos.PosY});
        if (event.Type == ImGuiInputEventType_MouseButton)
            row["events"].push_back({"button", event.MouseButton.Button, event.MouseButton.Down});
    }
    if (page) {
        if (page->run_state) {
            const auto& run = *page->run_state;
            row["run_state"] = run.state;
            row["run_step"] = run.step ? json(*run.step) : json();
        }
        row["cursor_live"] = page->cursor.live;
        row["cursor_step"] = page->cursor.step;
    }
    const auto* runtime = page_ == AppPage::Blueprint ? blueprint_page_->stroke_runtime() : nullptr;
    const auto* pen = runtime ? runtime->stroke_controller() : nullptr;
    if (!pen) return row.dump();
    row["revision"] = pen->revision();
    row["gesture"] = pen->gesture();
    row["raw"] = pen->pixels();
    const auto waiting = pen->waiting_revision();
    row["waiting"] = waiting ? json(*waiting) : json();
    row["submitted"] = pen->submitted();
    row["displayed"] = pen->displayed_id();
    row["active"] = nullptr;
    if (const auto* command = pen->active_command()) {
        auto& active = row["active"];
        active = {{"id", command->evaluation_id}, {"revision", pen->active_revision()}};
        if (const auto it = command->args.find("expand"); it != command->args.end() && it->contains("occlude"))
            active["square"] = it->at("occlude").value("size", 0);
        const auto values = command->buffers.find("values");
        if (values != command->buffers.end() && values->second && !values->second->empty() &&
            values->second->size() % sizeof(float) == 0) {
            std::vector<float> input(values->second->size() / sizeof(float));
            std::memcpy(input.data(), values->second->data(), values->second->size());
            active["input"] = input;
        }
    }
    const auto path = (pen_dir_ / "pen.f32").string();
    for (const auto& entry : pen->bindings.programs) {
        const auto& id = entry.first;
        const auto* input = runtime->stroke_frame(id);
        if (!input) continue;
        auto& panel = row["panels"][id];
        panel = {{"canvases", json::object()}, {"states", json::object()}, {"slots", json::object()}};
        float rect[4];
        if (blueprint_page_->panel_rect(id, rect)) panel["rect"] = {rect[0], rect[1], rect[2], rect[3]};
        if (const auto out = runtime->ui_panel_output(id))
            for (const auto& widget : out->widgets)
                if (widget.kind == "canvas") panel["canvases"][widget.label] = widget.rect;
        for (const auto* key : {"selected_layer", "selected_channel", "act_mode", "sort_mode",
                                "colormap", "target_class", "square_size"})
            if (input->states.contains(key)) panel["states"][key] = input->states.at(key);
        for (const auto& source : input->bound_sources) {
            if (source.slot.rfind("eval_", 0) != 0 || source.state != caliper::SourceState::ready ||
                source.evaluation_id.empty()) continue;
            auto& slot = panel["slots"][source.slot];
            slot = {{"id", source.evaluation_id}, {"step", source.step ? json(*source.step) : json()}};
            const auto found = input->raw_sources.find(source.slot);
            if (found == input->raw_sources.end()) continue;
            const auto& raw = found->second;
            if (raw.dtype != caliper_ui::UiRawDType::f32 || !raw.data || !raw.byte_len) continue;
            slot["shape"] = raw.shape;
            slot["count"] = raw.byte_len / sizeof(float);
            if (auto offset = frame_log_.sample(path, source.slot, raw.data, raw.byte_len)) slot["offset"] = *offset;
        }
    }
    return row.dump();
}
#endif

void CaliperApp::start_frame_log() {
    // CALIPER_FRAME_LOG: the columns of each frame's line (kFrameLogHeader), after the frame is
    // rendered. Times are milliseconds of the monotonic clock; frame_ms is the time since the
    // last frame began, work_ms the time this frame took after its start, wait_ms the wait of the
    // live page or of a hidden window for the 60 Hz tick (wait names it), poll_ms the time in
    // glfwPollEvents, drawable_ms the renderer's wait for the window's drawable and drawable 0 a
    // frame that got none. moves, buttons, wheel and other count the input events that ImGui
    // handled in this frame, and popup is 1 while a popup is open, which takes the press that
    // would start a drag elsewhere. The
    // panel columns describe the blueprint page's scene panel that holds a drag, else the one under
    // the pointer: whether it holds a drag, whether a pick waits for its readback, its scene
    // view's frame count, whether it redrew since the last line, its programs' frame count, the
    // newest step of the resources they drew, whether its last frame drew the camera it has now,
    // and that camera. The last column gives the scene height in window points.
    // "-" stands for a value that does not apply.
    static constexpr const char* kFrameLogHeader =
        "frame\tt_ms\tframe_ms\twork_ms\twait_ms\twait\tpoll_ms\tdrawable_ms\tdrawable\tpage\tfocused\toccluded\t"
        "moves\tbuttons\twheel\tother\tmouse_x\tmouse_y\tmouse_down\tpopup\tpanel\tpanel_down\tpick_pending\t"
        "scene_frames\tredrew\tprogram_frames\tstep\tdrawn_is_now\tcamera\tsources\tscene_height";
    // CALIPER_FRAME_LOG=<file>: one line per frame of the visible or hidden app
    // (shell/frame_log.h, log_frame()), for a person who records a stall.
    if (const char* fl = std::getenv(caliper_env::kFrameLog); fl && *fl) {
        std::string header = kFrameLogHeader;
#if CALIPER_WITH_BUILDER
        const char* shots = caliper_host::pen_trace_directory();
        if (blueprint_ui_ && blueprint_ui_->records_pen() && shots && *shots) {
            pen_dir_ = shots;
            header += "\tpen";
            // Avoid a framebuffer-only drawable at the first recorded frame.
            renderer_->trace_window_frame(0, {});
        }
#endif
        if (frame_log_.open(fl, header.c_str())) caliper_host::StderrLine() << "[frame log] " << fl;
        else caliper_host::StderrLine() << "[frame log] cannot open " << fl;
    }
}

void CaliperApp::log_frame(FrameTrace& trace) {
    if (!frame_log_.on()) return;
    // Unattended training can outlast the frame log. For a pen script,
    // count every draw but spend the log's rows only on labeled frames.
    ++trace.number;
    if (!pen_dir_.empty() && trace.current.phase.empty()) {
        trace.previous_top = trace.current.top;
        return;
    }
    const double end = frame_log_.now_ms();
    const caliper_host::HostRenderer::FrameWaits w = renderer_->frame_waits();
    int moves = 0, buttons = 0, wheel = 0, other = 0;
    for (const ImGuiInputEvent& e : ImGui::GetCurrentContext()->InputEventsTrail) {
        if (e.Type == ImGuiInputEventType_MousePos) ++moves;
        else if (e.Type == ImGuiInputEventType_MouseButton) ++buttons;
        else if (e.Type == ImGuiInputEventType_MouseWheel) ++wheel;
        else ++other;
    }
    const ImGuiIO& io = ImGui::GetIO();
    const unsigned down = (io.MouseDown[0] ? 1u : 0u) | (io.MouseDown[1] ? 2u : 0u) | (io.MouseDown[2] ? 4u : 0u);
    const char* page = page_ == AppPage::Landing    ? "landing"
                       : page_ == AppPage::Instrument ? "instrument"
                       : page_ == AppPage::Live       ? "live"
                                                      : "blueprint";
    char head[512];
    std::snprintf(head, sizeof head,
                  "%llu\t%.3f\t%.3f\t%.3f\t%.3f\t%s\t%.3f\t%.3f\t%d\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%.1f\t%.1f\t%u\t%d",
                  trace.number, trace.current.top,
                  trace.previous_top < 0 ? 0.0 : trace.current.top - trace.previous_top, end - trace.current.top,
                  trace.current.wait_ms, trace.current.wait, trace.current.poll_ms, w.drawable_ms,
                  w.drawable ? 1 : 0, page, glfwGetWindowAttrib(window_, GLFW_FOCUSED), w.occluded, moves, buttons,
                  wheel, other, ImGui::IsMousePosValid() ? io.MousePos.x : -1.0f,
                  ImGui::IsMousePosValid() ? io.MousePos.y : -1.0f, down,
                  ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) ? 1 : 0);
    trace.previous_top = trace.current.top;
    std::string line = head;
    caliper_host::BlueprintPage::ScenePanelProbe p;
    const std::string panel =
        page_ == AppPage::Blueprint ? blueprint_page_->scene_panel_at(io.MousePos.x, io.MousePos.y) : std::string();
    if (!panel.empty() && blueprint_page_->scene_probe(panel, &p)) {
        const std::string now = p.camera.substr(0, p.camera.find(" target_px"));
        const bool redrew = panel == trace.panel && p.scene_frames != trace.scene_frames;
        line += "\t" + panel + "\t" + (p.down ? "1" : "0") + "\t" + (p.pick_pending ? "1" : "0") + "\t" +
                std::to_string(p.scene_frames) + "\t" + (panel == trace.panel ? (redrew ? "1" : "0") : "-") +
                "\t" + std::to_string(p.program_frames) + "\t" + std::to_string(p.step) + "\t" +
                (p.drawn == now ? "1" : "0") + "\t" + p.drawn;
        trace.panel = panel;
        trace.scene_frames = p.scene_frames;
    } else {
        line += "\t-\t-\t-\t-\t-\t-\t-\t-\t-";
        trace.panel.clear();
    }
    line += "\t" + (page_ == AppPage::Blueprint ? blueprint_page_->source_frame_json() : "{}");
    line += '\t';
    line += p.rect[3] > 0.0f ? std::to_string(p.rect[3]) : "-";
    if (!pen_dir_.empty()) line += "\t" + trace.current.pen;
    frame_log_.line(line, !trace.current.pen.empty());
}

void CaliperApp::sync_alive_host() {
#if CALIPER_WITH_BUILDER && defined(CALIPER_WITH_ALIVE) && CALIPER_WITH_ALIVE
    caliper_alive::AliveHostFrameInput in;
    in.steady_now_ns = caliper_alive::now_steady_ns();
    in.wall_now_ns = caliper_alive::now_wall_ns();
    in.renderer_name = renderer_ ? renderer_->name() : "";
    in.device = &caliper_host::device_info();
    in.workspace_dir = workspace_dir_;
    in.build_mode = (page_ == AppPage::Blueprint && blueprint_page_ && blueprint_page_->build_mode());
    in.copies = providers_.live_views();
    // A remote producer is already up. No local launch or log belongs to this session.
    in.attached_managed_run_id = live_managed_run_;
    const bool external_stream =
        stream_demo_ ||
        (live_.attached() && !live_url_.empty() && live_managed_run_.empty());
    if (external_stream) {
        demo_launch_without_child_.reset();
    } else {
        in.app_launch_without_child.swap(demo_launch_without_child_);
        // A press that waits in the command queue has no run yet, thus no earlier run takes its place.
        const bool select_run = !demo_run_request_.valid() && !in.app_launch_without_child;

        auto is_ended_state = [](const std::string& state) {
            return state == "finished" || state == "exited" || state == "failed" || state == "stopped";
        };
        auto is_active_managed_run = [&](const caliper_builder::RunEntry& entry) {
            if (!entry.managed) return false;
            return entry.state == "starting" || entry.state == "running" ||
                   entry.state == "paused" || entry.state == "pausing" ||
                   entry.state == "stepping" ||
                   (entry.attached && !is_ended_state(entry.state));
        };

        // Prefer a newer starting managed run or an active attached managed run over an ended
        // live_managed_run_; otherwise select the newest active managed run, then fall back
        // to live_managed_run_ or the newest managed run when no launch is in flight.
        const caliper_builder::RunEntry* chosen_run = nullptr;
        if (!demo_launch_run_id_.empty() && select_run) {
            const auto it = std::find_if(demo_runs_cache_.begin(), demo_runs_cache_.end(),
                [&](const auto& entry) { return entry.id == demo_launch_run_id_; });
            if (it != demo_runs_cache_.end()) chosen_run = &*it;
            in.app_launch_owns_managed_run = true;
            in.managed_run_id = demo_launch_run_id_;
            in.managed_run_state = chosen_run ? chosen_run->state : "starting";
            if (chosen_run && (is_ended_state(chosen_run->state) || chosen_run->id == live_managed_run_))
                demo_launch_run_id_.clear();
        }
        const bool select_general_run = select_run && !in.app_launch_owns_managed_run;
        if (select_general_run && !live_managed_run_.empty()) {
            for (auto it = demo_runs_cache_.rbegin(); it != demo_runs_cache_.rend(); ++it) {
                if (it->managed && it->state == "starting" && it->id != live_managed_run_) {
                    chosen_run = &*it;
                    break;
                }
            }
            if (!chosen_run) {
                for (auto it = demo_runs_cache_.rbegin(); it != demo_runs_cache_.rend(); ++it) {
                    if (it->id == live_managed_run_ && is_active_managed_run(*it)) {
                        chosen_run = &*it;
                        break;
                    }
                }
            }
        }
        if (!chosen_run && select_general_run) {
            for (auto it = demo_runs_cache_.rbegin(); it != demo_runs_cache_.rend(); ++it) {
                if (is_active_managed_run(*it)) {
                    chosen_run = &*it;
                    break;
                }
            }
        }
        if (!chosen_run && select_general_run) {
            if (!live_managed_run_.empty()) {
                for (auto it = demo_runs_cache_.rbegin(); it != demo_runs_cache_.rend(); ++it) {
                    if (it->managed && it->id == live_managed_run_) {
                        chosen_run = &*it;
                        break;
                    }
                }
            }
            if (!chosen_run) {
                for (auto it = demo_runs_cache_.rbegin(); it != demo_runs_cache_.rend(); ++it) {
                    if (it->managed) {
                        chosen_run = &*it;
                        break;
                    }
                }
            }
        }
        if (chosen_run) {
            in.managed_run_id = chosen_run->id;
            in.managed_run_state = chosen_run->state;
            in.managed_run_error = chosen_run->error.value_or("");
        }
        if (!workspace_dir_.empty() && !in.managed_run_id.empty()) {
            in.load_log_path =
                (std::filesystem::path(workspace_dir_) / "runs" / in.managed_run_id / "launch.tsv").string();
        }
        if (in.load_log_path.empty() && !in.app_launch_without_child) {
            if (const char* env_log = std::getenv(caliper_env::kLoadLog); env_log && *env_log) {
                in.load_log_path = env_log;
            }
        }
    }

    in.live = &live_;
    in.live_url = live_url_;
    in.live_step = caliper_host::LoadingRun::step();
    in.live_rate = caliper_host::LoadingRun::rate();
    if (live_.attached() && !live_url_.empty())
        in.read_network_attachment(live_.core());
    in.session = session_ ? session_->session() : nullptr;
    if (loader_) {
        in.tabs.reserve(static_cast<std::size_t>(loader_->count()));
        for (int i = 0; i < loader_->count(); ++i) {
            const auto& entry = loader_->at(i);
            const std::string tab_id = loader_->saved_id(entry);
            if (!tab_id.empty() && !entry.blueprint_path.empty()) {
                in.tabs.push_back({tab_id, entry.blueprint_path});
            }
        }
    }
    in.browser_page = !api_.browser_connection().empty();
    const auto frame = in.session ? in.session->frame_snapshot() : nullptr;
    in.program_statuses = frame ? frame->graph->programs : program_host_.status();
    caliper_alive::alive_host().sync(in);
#endif
}

void CaliperApp::show_alive_host() {
#if CALIPER_WITH_BUILDER && defined(CALIPER_WITH_ALIVE) && CALIPER_WITH_ALIVE
    caliper_alive::ShownFrameInput in;
    in.session = session_ ? session_->session() : nullptr;
    in.live = &live_;
    in.live_url = live_url_;
    in.live_step = caliper_host::LoadingRun::step();
    in.attached_managed_run_id = live_managed_run_;
    const auto frame = in.session ? in.session->frame_snapshot() : nullptr;
    in.program_statuses = frame ? frame->graph->programs : program_host_.status();
    in.side_chat = chat_ ? caliper_host::chat_pane_chat(*chat_) : nullptr;
    caliper_alive::alive_host().show(in);
#endif
}

// A failed job (JobView::failed) is kept by the tray until the user
// clears finished jobs, and written to Activity once. The job system's
// own entry does not last that long: going Home joins the instrument's jobs
// and drops every entry, and a failed instrument job is what quarantines
// its instrument and sends the host Home. Job ids never repeat.
void CaliperApp::note_failed_jobs(const std::vector<caliper_host::JobSystem::JobView>& views) {
    jobs_tray_.note_failures(views, [this](const caliper_host::JobsTray::Failure& f) {
        landing_.log("job failed", f.label, f.reason);
    });
}

} // namespace caliper_app
