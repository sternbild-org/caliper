// Draw the live page at the live frame cadence.
// CaliperApp owns the state. The frame thread handles errors within the app.
#pragma once

    void set_live_title() {
        std::string detail = live_script_ + " (pid " + std::to_string(live_pid_) + ")";
        if (live_.attached() && !live_.status().alive && !live_.status().pending)
            detail += " - session ended";
        glfwSetWindowTitle(window_, app_window_title(detail).c_str());
    }

    // The live page draws at up to 60 fps, like caliper-viewer's 60 Hz timer:
    // instead of drawing at the display's rate (120 Hz on ProMotion), the loop
    // waits out the rest of each 1/60 s for events, so attaching costs the
    // training script's GPU no more than the standalone viewer does.
    void wait_for_live_frame() {
        constexpr double kFrame = 1.0 / 60.0;
        const double next = live_frame_t_ + kFrame;
        // glfwWaitEventsTimeout dispatches callbacks during the wait. Leave events queued
        // until the renderer finishes its display wait and can consume them immediately.
        for (double t = glfwGetTime(); t < next; t = glfwGetTime())
            std::this_thread::sleep_for(std::chrono::duration<double>(next - t));
        live_frame_t_ = glfwGetTime();
    }

    // The live page: the session's views as windows on a docked desktop like
    // the instrument page's (they tile into the work area on first appearance
    // and can be moved, resized or docked; the layout persists in imgui.ini),
    // under the same page bar and status bar. Home goes to the landing with
    // the session still attached; Detach ends the attachment. Both act after
    // the frame.
    void draw_live_page() {
        const auto& st = live_.status();
        bool go_back = false;
        bool detach = false;
        // Dev hook: CALIPER_HOME_AFTER=<sec>, as on the instrument page: Home
        // once, N sec after the live page first opened; the session stays
        // attached, and the live page opened again (F5) stays.
        if (const char* ha = std::getenv(caliper_env::kHomeAfter)) {
            static double page_t0 = -1.0;
            static bool fired = false;
            if (page_t0 < 0) page_t0 = glfwGetTime();
            if (!fired && glfwGetTime() - page_t0 >= std::atof(ha)) go_back = fired = true;
        }

        // Page bar: Home, Detach, the script, then its state. The live
        // diamond is filled and breathes while the script runs and is
        // outlined once it has gone (SPEC §6.5); SESSION ENDED is in capitals,
        // in parchment, as the jobs tray writes FAILED (bronze stays for focus
        // and selection).
        if (caliper_host::begin_page_bar()) {
            if (sternbild::key_button("", "Home")) go_back = true;
            if (blueprint_ui_) blueprint_ui_->remember_page_item("page:home");
            if (sternbild::key_button("", "Detach")) detach = true;
            if (blueprint_ui_) blueprint_ui_->remember_page_item("page:detach");

            const bool show_chat = caliper_host::ChatPane::built();
#if CALIPER_WITH_BUILDER && defined(__APPLE__)
            const bool show_demo = can_open_live_mnist();
#else
            const bool show_demo = false;
#endif
            const float gap = ImGui::GetStyle().ItemSpacing.x;
            const float chat_width = show_chat ? caliper_host::ChatPane::toggle_width() + gap : 0.0f;
            const float demo_width = show_demo ? sternbild::key_button_width("Open MNIST Demo") + gap : 0.0f;
            const char* state = st.alive ? (st.pending ? "waiting for the session to start" : "live")
                                         : "SESSION ENDED";
            const float status_width = ImGui::CalcTextSize(live_script_.c_str()).x + ImGui::CalcTextSize(state).x +
                (st.alive ? 0.0f : ImGui::CalcTextSize("the script has exited; its last frames stay").x) + 8.0f + 6.0f * gap;
            const float end = ImGui::GetWindowContentRegionMax().x - sternbild::metric::pad;
            const bool compact = ImGui::GetCursorPosX() + chat_width + demo_width + status_width > end;

            const auto draw_actions = [&](bool in_popup) {
#if CALIPER_WITH_BUILDER && defined(__APPLE__)
                if (show_demo) {
                    if (!compact) ImGui::Separator();
                    if (sternbild::word_button("Open MNIST Demo")) {
                        if (in_popup) ImGui::CloseCurrentPopup();
                        save_prompt_.ask("open MNIST", [this, session = st.session] {
                            pending_mnist_session_ = session;
                        });
                    }
                    if (blueprint_ui_) blueprint_ui_->remember_page_item("live:mnist");
                }
#endif
                if (show_chat) {
                    if (!compact && end - chat_width > ImGui::GetCursorPosX())
                        ImGui::SetCursorPosX(end - chat_width);
                    if (chat_->draw_toggle() && in_popup) ImGui::CloseCurrentPopup();
                    if (blueprint_ui_) blueprint_ui_->remember_page_item("page:chat");
                }
            };
            if (compact && ImGui::GetCursorPosX() + chat_width + demo_width > end) {
                if (sternbild::key_button("", "Actions")) ImGui::OpenPopup("Live actions");
                if (blueprint_ui_) blueprint_ui_->remember_page_item("page:actions");
                if (ImGui::BeginPopup("Live actions")) {
                    draw_actions(true);
                    ImGui::EndPopup();
                }
            } else if (compact) {
                draw_actions(false);
            }
            ImGui::Separator();
            ImGui::PushStyleColor(ImGuiCol_Text, sternbild::col::secondary);
            ImGui::TextUnformatted(live_script_.c_str());
            ImGui::PopStyleColor();
            ImGui::Separator();
            const bool running = st.alive && !st.pending;
            ImGui::Dummy(ImVec2(8.0f, ImGui::GetFrameHeight()));
            {
                const ImVec2 mn = ImGui::GetItemRectMin();
                const ImVec2 mx = ImGui::GetItemRectMax();
                const float phase = (float)std::fmod(ImGui::GetTime(), 2.4) / 2.4f;
                const float alpha = running ? 0.725f + 0.275f * std::cos(phase * 6.2831853f)
                                            : 1.0f;
                sternbild::diamond(ImGui::GetWindowDrawList(),
                                   ImVec2(std::floor((mn.x + mx.x) * 0.5f),
                                          std::floor((mn.y + mx.y) * 0.5f)),
                                   4.0f,
                                   sternbild::with_alpha(sternbild::col::parchment,
                                                         (int)(255.0f * alpha)),
                                   running);
            }
            if (st.pending && st.alive) {
                ImGui::PushStyleColor(ImGuiCol_Text, sternbild::col::secondary);
                ImGui::TextUnformatted("waiting for the session to start");
                ImGui::PopStyleColor();
            } else if (!st.alive) {
                ImGui::PushStyleColor(ImGuiCol_Text, sternbild::col::parchment);
                ImGui::TextUnformatted("SESSION ENDED");
                ImGui::PopStyleColor();
                ImGui::PushStyleColor(ImGuiCol_Text, sternbild::col::secondary);
                ImGui::TextUnformatted("the script has exited; its last frames stay");
                ImGui::PopStyleColor();
            } else {
                ImGui::PushStyleColor(ImGuiCol_Text, sternbild::col::secondary);
                ImGui::TextUnformatted("live");
                ImGui::PopStyleColor();
            }
            if (!compact) draw_actions(false);
            ImGui::EndMainMenuBar();
        }

        // The run bar (wire protocol 3.1) under the page bar, for a stream:
        // the run state, pause, resume and step, the script's parameters and
        // actions, and why they are off when they are.
        caliper_live::RunControls* rc = live_.controls();
        const caliper_live::ControlsLook look = house_controls_look();
        if (rc) {
            sternbild::control_bar_begin();
            caliper_live::draw_run_bar(*rc, look, ImGui::GetContentRegionAvail().x);
            sternbild::control_bar_end();
        }

        // Status bar: the machine, then the session's facts.
        sternbild::status_bar_begin();
        draw_host_status_items(renderer_->name());
        caliper_alive::draw_host_alive_status_items();
        {
            char text[64];
            std::snprintf(text, sizeof text, "pid %d", live_pid_);
            sternbild::status_item(text);
            std::snprintf(text, sizeof text, st.views == 1 ? "%d view" : "%d views", st.views);
            sternbild::status_item(text);
            if (st.fps > 0.0) {
                std::snprintf(text, sizeof text, "%.0f fps", st.fps);
                sternbild::status_item(text);
            }
            if (st.rtt_ms) {
                std::snprintf(text, sizeof text, "%.2f ms RTT", *st.rtt_ms);
                sternbild::status_item(text);
            } else if (st.latency_ms > 0.0) {
                std::snprintf(text, sizeof text, "%.0f ms to screen", st.latency_ms);
                sternbild::status_item(text);
            }
            if (!st.alive) sternbild::status_item("session ended");
        }
        sternbild::status_bar_end();
        jobs_tray_.draw();   // above the status bar while it is open
        chat_->draw_column();   // the side chat's column at the right, while open

        // Its own dock space id, so the instrument page's docked layout never
        // shows through on this page (and the reverse). The views tile the
        // work area the bars leave this frame.
        const ImRect area = caliper_host::work_area();
        caliper_host::dock_space_over_work_area(ImGui::GetID("caliper_live_dockspace"),
                                                ImGuiDockNodeFlags_PassthruCentralNode);
        // The selection's details take a pane at the right edge while a
        // selection has them; the views tile what is left.
        float views_w = area.GetWidth();
        if (rc && rc->details()) {
            const float pane_w = std::floor(std::min(380.0f, area.GetWidth() * 0.4f));
            views_w -= pane_w;
            ImGui::SetNextWindowPos(ImVec2(area.Min.x + views_w, area.Min.y));
            ImGui::SetNextWindowSize(ImVec2(pane_w, area.GetHeight()));
            const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                           ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                           ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings;
            if (ImGui::Begin("##caliper_live_selection", nullptr, flags)) {
                const caliper_live::LinkedSelection* sel = rc->details();
                sternbild::pane_header("Selection", sel->space.c_str(), nullptr, false);
                caliper_live::draw_selection_details(*rc, look);
            }
            ImGui::End();
        }
        live_.draw(area.Min.x, area.Min.y, views_w, area.GetHeight(),
                   ImGui::GetIO().DisplayFramebufferScale.x);
        caliper_alive::draw_host_launch_log_overlay(area);

        if (detach) pending_detach_ = true;
        else if (go_back) pending_live_home_ = true;
    }
