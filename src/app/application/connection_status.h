// Update the connection indicators from the host state.
// CaliperApp owns the state. The frame thread handles errors within the app.
#pragma once

    void sync_alive_host() {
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
