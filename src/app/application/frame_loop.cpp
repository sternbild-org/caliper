// The frame thread drives input, draw, capture and deferred actions in order.
// CaliperApp owns the frame state and reports job failures to Activity.
#include "app/application/application.h"
#include "app/application/window_input.h"
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/blueprint_ui_driver.h"
#include "app/pages/instrument_page.h"
#include "app/pages/landing_screen.h"
#include "app/pages/recent_workspaces.h"
#include "app/platform/folder_picker.h"
#include "app/shell/stderr_line.h"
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
#include <backends/imgui_impl_glfw.h>
#include <caliper/abi.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <imgui.h>
#include <imgui_internal.h>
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
#include "core/session/event.h"
#include "core/session/runner_commands.h"
#include "core/session/session.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/loading/loading_run.h"
#include <caliper/embed.h>
#include <cstddef>
#include <filesystem>
#include <optional>
#endif
#if defined(__APPLE__)
#include "app/platform/desktop_menu.h"
#include <memory>
#include <sys/resource.h>
#endif
#if defined(__APPLE__) && CALIPER_WITH_BUILDER
#include "core/source_gate.h"
#include "runtime/blueprint_runtime/stroke_evidence.h"
#include "runtime/interface_engine/ui_vm.h"
#include <cstring>
#include <nlohmann/json.hpp>
#endif
#if CALIPER_WITH_BUILDER && !defined(CALIPER_LIVE_UNSUPPORTED)
#include "runtime/live/live_net_source.h"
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

void CaliperApp::run() {
#ifdef __APPLE__
    std::unique_ptr<caliper_host::DesktopMenu> menu;
    if (!hidden_) {
        menu = std::make_unique<caliper_host::DesktopMenu>(window_,
            [this](auto action) { return desktop_menu_enabled(action); });
    }
#endif
    // Dev hook: CALIPER_EXIT_AFTER=<seconds> requests a NORMAL window
    // close after N seconds — exercising the full teardown path
    // (on_cleanup, dlclose policy, renderer/context destruction) that
    // aliveness kill-checks skip. Clean-exit regressions hide there.
    double exit_after = 0.0;
    if (const char* ea = std::getenv(caliper_env::kExitAfter))
        exit_after = std::atof(ea);
    const double t0 = glfwGetTime();

    while (!glfwWindowShouldClose(window_) || loader_->close_processes_for_quit() || recent_updates_pending()) {
        if (exit_after > 0.0 && glfwGetTime() - t0 >= exit_after)
            glfwSetWindowShouldClose(window_, GLFW_TRUE);
        if (g_app_stop) glfwSetWindowShouldClose(window_, GLFW_TRUE);
        if (hidden_) {
            // A safety net: nothing in the app shows the window, but a
            // window that became visible is hidden again at once.
            if (glfwGetWindowAttrib(window_, GLFW_VISIBLE)) {
                glfwHideWindow(window_);
                caliper_host::StderrLine() << "[hidden] the window became visible and was hidden again";
            }
        }
        if (frame_log_.on()) {
            frame_times_ = FrameTimes{};
            frame_times_.top = frame_log_.now_ms();
        }
        if (page_ == AppPage::Live) {
            wait_for_live_frame();
            if (frame_log_.on()) {
                frame_times_.wait_ms = frame_log_.now_ms() - frame_times_.top;
                frame_times_.wait = "live_page_tick";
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
#if CALIPER_WITH_BUILDER
        if (pending_stream_ && !pending_stream_->link.empty() &&
            !session_->opening() && !session_->worker_busy()) {
            auto request = std::move(*pending_stream_);
            pending_stream_.reset();
            attach_stream(std::move(request));
        }
        for (auto& [_, probe] : demo_feature_probes_) probe.frame();
        if (!builtin_demos_.empty() && agent_settings_.revision() != demo_agent_revision_) {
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
#if CALIPER_WITH_BUILDER && !defined(CALIPER_LIVE_UNSUPPORTED)
        if (!pending_mnist_session_.empty()) {
            // A save prompt can outlive the selection on the Live page.
            if (page_ == AppPage::Live && pending_mnist_session_ == live_.status().session &&
                can_open_live_mnist()) {
                caliper_live::StreamUrl url;
                std::string why;
                if (caliper_live::parse_stream_url(live_url_, &url, &why))
                    launch_builtin_demo_now("mnist", "class_separation", url.ws_url + "&session=" + pending_mnist_session_);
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
        approvals_->frame(session_->session(), session_->worker_busy(), glfwGetTime());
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
        // Completed-run Run Again header action (modeled on GitHub Actions' workflow run
        // header Re-run action): offered only when the built-in demo has an ended run and no
        // live run, following the Launch restart path (#302).
        const bool show_run_again =
            active_demo_ && !stream_demo_ && runner_ && session_->session() &&
            pending_demo_launch_id_.empty() && pending_demo_run_.empty() &&
            !demo_open_inflight_ && pending_blueprint_open_.empty() &&
            caliper_host::can_run_demo_again(*active_demo_, workspace_dir_, demo_runs_cache_, demo_script_check_);
        if (show_run_again) {
            blueprint_page_->set_run_again([this] {
                if (!active_demo_ || page_run_again_) return;
                page_run_again_.emplace();
                page_run_again_failed_ = false;
                demo_without_run_ = false;
                demo_launch_by_person_ = true;
                const std::string current = blueprint_page_->instrument_id();
                if (auto* s = session_->session())
                    s->set_page_run_transition(caliper_builder::Session::PageRunTransition::starting);
                pending_demo_run_ = current.empty() ? caliper_host::demo_start_instrument(*active_demo_) : current;
                pending_mnist_script_run_ = active_demo_->id == "mnist" && active_demo_->demo_dir.empty() &&
                    blueprint_ui_ && blueprint_ui_->take_mnist_launch_click(caliper_host::BlueprintUiDriver::MnistLaunch::again);
            });
        } else {
            blueprint_page_->set_run_again({});
        }
#endif
        chat_->frame(*session_);   // the side chat polls its agent
        note_blueprint_instruments();
        note_drops();
        if (frame_log_.on() && !pen_dir_.empty() && blueprint_ui_ && !blueprint_ui_->pen_phase().empty()) {
            frame_times_.phase = blueprint_ui_->pen_phase();
            frame_times_.image = "pen-" + std::to_string(frame_no_ + 1) + ".bgra";
            renderer_->trace_window_frame(frame_no_ + 1, (pen_dir_ / frame_times_.image).string());
        }
        captures_.before_frame(*renderer_, [this](uint64_t t, int status, const std::string& why) {
            capture_error(t, status, why);
        });

        renderer_->new_frame_with_input([&] {
            // The drawable wait must finish before callbacks queue this frame's input.
            const double poll0 = frame_log_.on() ? frame_log_.now_ms() : 0.0;
            if (!hidden_) pointer_.before_poll(ImGui::GetIO());
            glfwPollEvents();
            if (frame_log_.on()) frame_times_.poll_ms = frame_log_.now_ms() - poll0;
#ifdef __APPLE__
            if (menu) menu->dispatch();
#endif
            // Hidden tests supply input at the same point as native callbacks.
#ifdef __APPLE__
            if (frame_log_.on() && !frame_times_.phase.empty()) {
                struct rusage cpu{};
                if (getrusage(RUSAGE_SELF, &cpu) == 0)
                    frame_times_.cpu_us = (cpu.ru_utime.tv_sec + cpu.ru_stime.tv_sec) * 1000000LL +
                                          cpu.ru_utime.tv_usec + cpu.ru_stime.tv_usec;
                frame_times_.input_ns = caliper_load::now();
            }
#endif
            if (ui_driver_ && (page_ == AppPage::Live || (page_ == AppPage::Blueprint && ui_driver_->blueprint_step())))
                feed_ui_driver();
            if (blueprint_ui_ && (page_ == AppPage::Blueprint || page_ == AppPage::Live || page_ == AppPage::Landing ||
                             page_ == AppPage::Instrument))
                feed_blueprint_ui();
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
        if (auto* s = session_->session()) {
            using Transition = caliper_builder::Session::PageRunTransition;
            if (page_run_again_) {
                const auto& id = *page_run_again_;
                const auto entry = std::find_if(demo_runs_cache_.begin(), demo_runs_cache_.end(),
                    [&](const auto& run) { return run.id == id; });
                if ((id.empty() && pending_demo_run_.empty()) ||
                    (entry != demo_runs_cache_.end() &&
                     (entry->state == "failed" || entry->state == "exited" || entry->state == "stopped"))) {
                    page_run_again_.reset();
                    page_run_again_failed_ = true;
                } else if (!id.empty() && live_.attached() && live_managed_run_ == id && s->history().run() == id) {
                    page_run_again_.reset();
                }
            }
            // Opening an instrument can reuse the attached run or start no child.
            // Only a run transition supersedes the snapshot's run state.
            s->set_page_run_transition(page_run_again_
                ? Transition::starting : page_run_again_failed_ ? Transition::failed
                : starting_demo ? Transition::starting : Transition::none);
        }
        caliper_host::LoadingRun run_frame(session_->run_control(), live_, mnist_project, mnist_attachment, starting_demo);
#endif

        // Jobs tray (§7.5), on every page while a job runs or a failure
        // is kept (pages/instrument_page.h): this frame's jobs and whether
        // its strip is open. Each page draws the strip between its status
        // bar and its dock space, so the dock space ends above it.
        // Failures are kept until cleared, see note_failed_jobs.
        {
            auto views = caliper_host::host_job_system().views();
            note_failed_jobs(views);
            jobs_tray_.begin_frame(std::move(views), glfwGetTime());
        }
        sync_alive_host();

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
            ctx.after_bars = [this] { jobs_tray_.draw(); };
            ctx.attach_url = [this](const std::string& u) { attach_stream(u); };
            // The attached session, which the command bar shows with F5
            // Live page, the way back to it.
            LandingScreen::LiveSession live_row;
            if (live_.attached()) {
                live_row.session = live_.status().session;
                live_row.script = live_script_;
                live_row.ended = !live_.status().alive && !live_.status().pending;
                ctx.live = &live_row;
                ctx.show_live = [this] { show_live_page(); };
            }
#if CALIPER_WITH_BUILDER
            LandingScreen::RunPreview run_preview;
            // Detach leaves the last run selected in the workspace history. A newer
            // entry can belong to a different run, even with the same script.
            std::string retained_run;
            if (!ctx.live && !starting_demo && !demo_runs_cache_.empty()) {
                if (auto* session = session_->session()) retained_run = session->history().run();
            }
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
                            caliper_builder::Error error;
                            if (!runner_->control_of(id, &error)) landing_.log("attach failed", id, error.message);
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
                    if (!terminal || current->state != "exited")
                        run_preview.state = current->state;
                    if (current->step && *current->step >= 0)
                        run_preview.step = static_cast<std::uint64_t>(*current->step);
                    auto sample = [](const std::optional<caliper_host::RunSample>& source)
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
#ifdef __APPLE__
            // Show in Finder in a row's menu; a hidden app opens no Finder
            // window and only says it in the Event Log.
            ctx.show_in_finder = [this](const std::string& folder) {
                landing_.log("show in finder", home_relative(folder));
                if (!hidden_) caliper_host::reveal_in_finder(folder);
            };
#endif
#if CALIPER_WITH_BUILDER
            save_prompt_.instruments.bind(ctx, *session_, save_prompt_);
            ctx.agent_settings = [this] { agent_settings_.set_open(true); };
            if (!builtin_demos_.empty() || !external_demos_.empty()) {
                ctx.demos = build_landing_demos();
                ctx.launch_demo = [this](const std::string& id) {
                    const bool mnist_script = id == "mnist" && blueprint_ui_ &&
                        blueprint_ui_->take_mnist_launch_click(caliper_host::BlueprintUiDriver::MnistLaunch::initial);
                    request_launch_demo(id, {}, true, mnist_script);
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
            draw_live_page();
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
                                      &save_prompt_, popup_open_prev_).home || go_back)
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
                &jobs_tray_);
            if (blueprint_ui_) blueprint_ui_->remember_page_item("page:home", page.home_rect);
            if (page.home) go_back = true;

            if (!page.alive) {            // quarantined mid-frame
                go_back = true;
                // A failed job that caused it goes in Activity first.
                note_failed_jobs(caliper_host::host_job_system().views());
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
            if (go_back) pending_home_ = active_instrument_;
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
        // The widget agent's settings, over whatever page is shown, in the
        // work area; ⌘, opens them anywhere.
        agent_settings_.frame();
        if (agent_settings_.is_open()) {
            const ImGuiViewport* vp = ImGui::GetMainViewport();
            agent_settings_.draw(vp->WorkPos.x, vp->WorkPos.y, vp->WorkSize.x, vp->WorkSize.y,
                                 caliper_host::house_blueprint_look());
        } else if (page_ == AppPage::Landing && agent_settings_.has_first_launch_offer()) {
            const ImGuiViewport* vp = ImGui::GetMainViewport();
            agent_settings_.draw_first_launch(vp->WorkPos.x, vp->WorkPos.y, vp->WorkSize.x, vp->WorkSize.y,
                                              caliper_host::house_blueprint_look());
        }
        if (active_demo_ && runner_ && session_->session() && !session_->worker_busy()) {
            session_->session()->history().retain_programs(demo_capture_.programs);
            // Reopening a project or using an external stream never starts a local trainer.
            if ((demo_without_run_ || stream_demo_) && !pending_demo_run_.empty()) {
                pending_demo_run_.clear();
                pending_mnist_script_run_ = false;
                demo_without_run_ = false;
            }
            if (!pending_demo_run_.empty() && !demo_open_inflight_ && pending_blueprint_open_.empty()) {
                // The person's own launch of the unchanged shipped demo starts its run at once. No card
                // and no panel come up, and a launch by an agent or the API starts nothing.
                std::string run_error;
                std::string started_id;
                const bool mnist_script = std::exchange(pending_mnist_script_run_, false);
                if (!page_run_again_) page_run_again_failed_ = false;
                caliper_host::start_demo_run(*active_demo_, workspace_dir_, *runner_, demo_launch_by_person_,
                                             &run_error, &started_id,
                                             page_run_again_ ? &*page_run_again_ : nullptr);
                if (!run_error.empty()) {
                    landing_.log("run failed", active_demo_->title, run_error);
                    if (mnist_script && blueprint_ui_) blueprint_ui_->mnist_launch_refused();
                }
                if (demo_launch_by_person_) {
                    if (started_id.empty()) demo_launch_without_child_ = run_error;
                    else demo_launch_run_id_ = std::move(started_id);
                }
                // Refresh the cached run list immediately so the next frame sees the starting run
                // and hides Run Again without a one-frame flicker.
                if (auto fresh = runner_->try_list()) demo_runs_cache_ = std::move(*fresh);
                else demo_runs_cache_.clear();
                pending_demo_run_.clear();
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
#if defined(__APPLE__) && CALIPER_WITH_BUILDER
        if (frame_log_.on() && !frame_times_.phase.empty())
            frame_times_.pen = pen_frame(dw, dh, caliper_load::now());
#endif
        // The live camera can consume deferred motion during the draw.
        if (!hidden_) pointer_.after_frame(*ImGui::GetCurrentContext());

        // The captures: a read-back that has finished on the GPU answers
        // its calls; one still copying is picked up by a later frame.
        captures_.after_frame(
            *renderer_,
            [this](uint64_t t, uint32_t w, uint32_t h, std::vector<uint8_t> rgba) {
                if (t == caliper_host::AppSession::kCaptureTicket) session_->capture_ready(w, h, std::move(rgba));
                else if (t == caliper_host::BlueprintUiDriver::kShotTicket) { if (blueprint_ui_) blueprint_ui_->write_shot(w, h, rgba); }
                else api_.reply_capture(t, w, h, std::move(rgba));
            },
            [this](uint64_t t, int status, const std::string& why) { capture_error(t, status, why); });

        // Deferred Home and Detach of the live page, for the same
        // reason as the instrument teardown below: the views' textures and
        // imports are released only after the frame that drew them has
        // been rendered.
        if (pending_live_home_) {
            pending_live_home_ = false;
            leave_live_page();
        }
        if (pending_detach_) {
            pending_detach_ = false;
            detach_live();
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
        if (pending_home_ >= 0) {
            const int idx = pending_home_;
            pending_home_ = -1;
            leave_instrument_page(idx);
        }
        log_frame();
    }
}

#if defined(__APPLE__) && CALIPER_WITH_BUILDER
// Only the input of an installed replay identifies what this draw used.
// The worker and the catalog can already contain a different evaluation.
std::string CaliperApp::pen_frame(int width, int height, std::int64_t submit_ns) {
    using nlohmann::json;
    const auto scale = ImGui::GetIO().DisplayFramebufferScale;
    json row = {{"phase", frame_times_.phase}, {"image", frame_times_.image}, {"size", {width, height}},
                {"scale", {scale.x, scale.y}}, {"input_ns", frame_times_.input_ns}, {"submit_ns", submit_ns},
                {"cpu_us", frame_times_.cpu_us}, {"events", json::array()}, {"panels", json::object()}};
    for (const ImGuiInputEvent& event : ImGui::GetCurrentContext()->InputEventsTrail) {
        if (event.Type == ImGuiInputEventType_MousePos)
            row["events"].push_back({"move", event.MousePos.PosX, event.MousePos.PosY});
        if (event.Type == ImGuiInputEventType_MouseButton)
            row["events"].push_back({"button", event.MouseButton.Button, event.MouseButton.Down});
    }
    const auto run = session_->run_control()->state();
    row["run_state"] = run.state;
    row["run_step"] = run.step ? json(*run.step) : json();
    if (auto* session = session_->session()) {
        const auto cursor = session->history().cursor();
        row["cursor_live"] = cursor.live;
        row["cursor_step"] = cursor.step;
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

void CaliperApp::log_frame() {
    if (!frame_log_.on()) return;
    // Unattended training can outlast the frame log. For a pen script,
    // count every draw but spend the log's rows only on labeled frames.
    ++frame_no_;
    if (!pen_dir_.empty() && frame_times_.phase.empty()) {
        last_frame_top_ = frame_times_.top;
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
                  frame_no_, frame_times_.top,
                  last_frame_top_ < 0 ? 0.0 : frame_times_.top - last_frame_top_, end - frame_times_.top,
                  frame_times_.wait_ms, frame_times_.wait, frame_times_.poll_ms, w.drawable_ms,
                  w.drawable ? 1 : 0, page, glfwGetWindowAttrib(window_, GLFW_FOCUSED), w.occluded, moves, buttons,
                  wheel, other, ImGui::IsMousePosValid() ? io.MousePos.x : -1.0f,
                  ImGui::IsMousePosValid() ? io.MousePos.y : -1.0f, down,
                  ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) ? 1 : 0);
    last_frame_top_ = frame_times_.top;
    std::string line = head;
    caliper_host::BlueprintPage::ScenePanelProbe p;
    const std::string panel =
        page_ == AppPage::Blueprint ? blueprint_page_->scene_panel_at(io.MousePos.x, io.MousePos.y) : std::string();
    if (!panel.empty() && blueprint_page_->scene_probe(panel, &p)) {
        const std::string now = p.camera.substr(0, p.camera.find(" target_px"));
        const bool redrew = panel == log_panel_ && p.scene_frames != log_scene_frames_;
        line += "\t" + panel + "\t" + (p.down ? "1" : "0") + "\t" + (p.pick_pending ? "1" : "0") + "\t" +
                std::to_string(p.scene_frames) + "\t" + (panel == log_panel_ ? (redrew ? "1" : "0") : "-") +
                "\t" + std::to_string(p.program_frames) + "\t" + std::to_string(p.step) + "\t" +
                (p.drawn == now ? "1" : "0") + "\t" + p.drawn;
        log_panel_ = panel;
        log_scene_frames_ = p.scene_frames;
    } else {
        line += "\t-\t-\t-\t-\t-\t-\t-\t-\t-";
        log_panel_.clear();
    }
    line += "\t" + (page_ == AppPage::Blueprint ? blueprint_page_->source_frame_json() : "{}");
    line += '\t';
    line += p.rect[3] > 0.0f ? std::to_string(p.rect[3]) : "-";
    if (!pen_dir_.empty()) line += "\t" + frame_times_.pen;
    frame_log_.line(line, !frame_times_.pen.empty());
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
    // A remote producer is already up. No local launch or log belongs to this session.
    in.attached_managed_run_id = live_managed_run_;
    const bool external_stream =
        stream_demo_ ||
        (live_.attached() && !live_url_.empty() && live_managed_run_.empty() &&
         pending_demo_launch_id_.empty() && pending_demo_run_.empty() && !demo_open_inflight_);
    if (external_stream) {
        demo_launch_without_child_.reset();
    } else {
        in.app_launch_without_child.swap(demo_launch_without_child_);
        const bool run_launch_inflight = demo_launch_by_person_ && !demo_without_run_ &&
            (!pending_demo_launch_id_.empty() || !pending_demo_run_.empty());
        in.app_launch_inflight = run_launch_inflight;
        const bool select_run = !run_launch_inflight && !in.app_launch_without_child;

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
        if (in.load_log_path.empty() && !run_launch_inflight && !in.app_launch_without_child) {
            if (const char* env_log = std::getenv(caliper_env::kLoadLog); env_log && *env_log) {
                in.load_log_path = env_log;
            }
        }
    }

    in.live = &live_;
    in.live_url = live_url_;
    if (live_.attached() && !live_url_.empty())
        in.read_network_attachment(live_.core());
    in.session = (session_ && !session_->worker_busy()) ? session_->session() : nullptr;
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
    in.active_tab_id = blueprint_page_ ? blueprint_page_->instrument_id() : std::string();
    in.program_statuses = program_host_.status();
    in.side_chat = chat_ ? caliper_host::chat_pane_chat(*chat_) : nullptr;
    caliper_alive::alive_host().sync(in);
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

// The UI drivers' presses as the platform delivers them (CALIPER_TEST_UI's and
// CALIPER_TEST_BLUEPRINT_UI's `stale` drags): through ImGui's GLFW callback, which runs the app's
// callback above, with (x, y) as the pointer's place in the window, since a hidden window's
// real cursor is the person's and is not read here.
void CaliperApp::platform_button(int button, bool down, float x, float y) {
    press_at_valid_ = true;
    press_at_[0] = x;
    press_at_[1] = y;
    ImGui_ImplGlfw_MouseButtonCallback(window_, button, down ? GLFW_PRESS : GLFW_RELEASE, 0);
    press_at_valid_ = false;
}

void CaliperApp::feed_blueprint_ui() {
    blueprint_ui_->set_page(page_ == AppPage::Blueprint         ? "blueprint"
                       : page_ == AppPage::Landing    ? "landing"
                       : page_ == AppPage::Instrument ? "instrument"
                                                      : "live");
    blueprint_ui_->set_drop([this](std::vector<std::string> paths) { on_drop(std::move(paths)); });
    blueprint_ui_->set_choose_folder([this](const std::string& folder) { return landing_.choose_folder(folder); });
    blueprint_ui_->set_command_line(landing_.command_text());
    blueprint_ui_->set_cards([this] { return approvals_->shown_waiting(); });
    blueprint_ui_->set_platform_button([this](int b, bool down, float x, float y) { platform_button(b, down, x, y); });
    {
        const int sel = landing_.selected_index();
        blueprint_ui_->set_landing(landing_, sel >= 0 && sel < loader_->count() ? loader_->at(sel).manifest.id : std::string());
    }
    blueprint_ui_->set_save_prompt(&save_prompt_);
    blueprint_ui_->set_browser_back([this] { take_back_from_browser(); });
    blueprint_ui_->set_close([this] { request_window_close(); });
#if CALIPER_WITH_BUILDER
    blueprint_ui_->set_agent_settings(&agent_settings_);
#endif
    blueprint_ui_->feed(*blueprint_page_, *session_, chat_.get(), jobs_tray_.layout_pending());
    blueprint_ui_->clear_page_items();
    if (blueprint_ui_->take_shot_request()) captures_.add(caliper_host::BlueprintUiDriver::kShotTicket);
    for (const std::string& line : blueprint_ui_->take_log()) caliper_host::StderrLine() << "[ui] " << line;
    if (blueprint_ui_->quit()) glfwSetWindowShouldClose(window_, GLFW_TRUE);
    if (blueprint_ui_->done() && blueprint_ui_->released()) {   // a last click is released first
        caliper_host::StderrLine() << "[ui] " << (blueprint_ui_->error().empty() ? "done" : "stopped: " + blueprint_ui_->error());
        blueprint_ui_.reset();
    }
}

// CALIPER_TEST_UI's steps on the blueprint page (live_ui_driver.h): a scene
// panel of the open blueprint that draws its live scene, a pick or a drag in
// it, and a long poll of events.wait that waits on the event ring.
void CaliperApp::give_ui_driver_blueprint_hooks() {
#if CALIPER_WITH_BUILDER
    caliper_live::UiDriver::BlueprintHooks h;
    h.scene_ready = [this](const std::string& id) { return scene_panel_ready(id); };
    h.scene_pick = [this](const std::string& id, float u, float v) {
        return scene_panel_ready(id) && blueprint_page_->pick_scene(id, u, v);
    };
    h.scene_probe = [this](const std::string& id, float rect[4], std::string* probe) {
        caliper_host::BlueprintPage::ScenePanelProbe p;
        if (!scene_panel_ready(id) || !blueprint_page_->scene_probe(id, &p)) return false;
        for (int i = 0; i < 4; ++i) rect[i] = p.rect[i];
        *probe = "scene " + std::to_string(p.scene_frames) + " programs " + std::to_string(p.program_frames) +
                 " step " + std::to_string(p.step) + " down " + (p.down ? "1" : "0") + " pick " +
                 (p.pick_pending ? "1" : "0") + " camera " + p.camera + " drawn " + p.drawn;
        return true;
    };
    h.platform_button = [this](int b, bool down, float x, float y) { platform_button(b, down, x, y); };
    h.long_poll_held = [this](const std::string& kind) {
        caliper_builder::Session* s = session_->session();
        if (!s) return false;
        if (kind.empty()) return s->events().waiting() > 0;
        const std::optional<caliper_builder::EventKind> k = caliper_builder::event_kind_from_name(kind);
        return k && s->events().waiting(k) > 0;
    };
    ui_driver_->set_blueprint_hooks(std::move(h));
#endif
}

#if CALIPER_WITH_BUILDER
bool CaliperApp::scene_panel_ready(const std::string& id) {
    namespace blueprint = caliper_builder::blueprint;
    caliper_builder::Session* s = session_->session();
    CaliperCore* core = live_.core();
    if (page_ != AppPage::Blueprint || !s || !core) return false;
    const std::optional<caliper_builder::OpenBlueprint> open = s->open_blueprint();
    const blueprint::Panel* p = open ? open->blueprint.find_panel(id) : nullptr;
    if (!p || p->primitive != blueprint::Primitive::scene) return false;
    // A panel of entities draws its own scene, and another one the live scene that it binds.
    return blueprint_page_->scene_ready(id);
}
#endif

void CaliperApp::feed_ui_driver() {
    ui_driver_->feed(live_.core(), live_.controls());
    for (const std::string& line : ui_driver_->take_log()) caliper_host::StderrLine() << "[ui] " << line;
    if (ui_driver_->done()) {
        caliper_host::StderrLine() << "[ui] " << (ui_driver_->error().empty() ? "done" : "stopped");
        ui_driver_.reset();
    }
}

} // namespace caliper_app
