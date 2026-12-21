// Run the frame steps from the quit check through post-render work.
// CaliperApp owns the state. The frame thread handles errors within the app.
#pragma once

    void run() {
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
#if CALIPER_WITH_BUILDER && defined(__APPLE__)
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
