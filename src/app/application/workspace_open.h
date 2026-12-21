// Open a workspace and restore its instrument selection.
// CaliperApp owns the state. The frame thread handles errors within the app.
#pragma once

    // Open Project, New Project and a recent row's Open: the folder becomes
    // the workspace after "Save changes to <name>?" has answered, as a demo
    // launch does, and its workspace shows. The open project shows its
    // workspace again (JetBrains brings the open project's window forward).
    void request_project(const std::string& folder, const char* from) {
        if (caliper_host::same_project(folder, workspace_dir_)) {
            show_open_workspace();
            return;
        }
        const std::string name = std::filesystem::path(folder).filename().string();
        save_prompt_.ask("open " + name, [this, folder, from = std::string(from)] {
            pending_project_ = folder;
            pending_project_from_ = from;
        });
    }

    // Opens `folder` as the workspace (VS Code: any folder opens), puts it on
    // the recent projects and shows its workspace; a folder that is gone is
    // said in the log, and the start screen stays.
    void open_project_now(const std::string& folder, const std::string& from) {
        std::error_code ec;
        if (!std::filesystem::is_directory(folder, ec)) {
            landing_.log("project not opened", home_relative(folder), "the folder is not there");
            return;
        }
        switch_workspace(folder, from);
        // The recent-list update can arrive after Home draws its first frame.
        landing_.select_project(workspace_dir_);
        remember_project(workspace_dir_);
        show_project_workspace();
    }

    // The open project's name: its demo's title for a demo's own workspace,
    // else its folder's name.
    std::string project_name() const {
#if CALIPER_WITH_BUILDER
        if (active_demo_ && demo_workspace(workspace_dir_)) return active_demo_->title;
#endif
        return std::filesystem::path(workspace_dir_).filename().string();
    }

    // Opening a project lands in its workspace, as JetBrains, VS Code and Xcode
    // open a project in its window: the instrument that its session had open,
    // as JetBrains reopens the editors that were open; else its first
    // instrument tab; a project with no instrument shows its workspace page
    // with New Instrument. Once the session is open: the save prompt waits for
    // it, and nothing is unsaved in a workspace that has just opened.
    void show_project_workspace() {
#if CALIPER_WITH_BUILDER
        session_->ensure_open();
        save_prompt_.ask("open " + project_name(), [this] { open_first_instrument(); }, {},
                         [this] { resume_project_instrument(); }, /*resume_workspace=*/true);
#else
        page_ = AppPage::Landing;
#endif
    }

    // The open project's workspace again, from the start screen: the open
    // instrument's page, else as show_project_workspace(). It never asks to
    // save (JetBrains brings an open project's window forward). While a long
    // command or another process holds the workspace, the session cannot say
    // what is open, and the page keeps its last complete frame, so the page
    // shows.
    void show_open_workspace() {
        session_->ensure_open();
        if (session_->session() &&
            (session_->worker_busy() || caliper_host::BlueprintPage::has_open_blueprint(*session_)))
            open_blueprint_page();
        else show_project_workspace();
    }

    // The session's instrument, unless an update removed or renamed it since:
    // then the first tab, with no notice.
    void resume_project_instrument() {
        std::string id;
        caliper_host::SavePrompt::state(*session_, &id);
        if (!id.empty() && workspace_blueprint_entry(id) < 0) open_first_instrument();
        else open_blueprint_page();
    }

    // The project's first instrument tab, or its workspace page with no
    // instrument when it has none.
    void open_first_instrument() {
        std::string first;
#if CALIPER_WITH_BUILDER
        first = save_prompt_.instruments.tabs.first_available();
#endif
        if (first.empty()) {
            open_blueprint_page();
            return;
        }
        pending_blueprint_open_ = first;
        pending_blueprint_source_ = {"ui"};
        pending_mnist_script_open_ = false;
    }

    // Switches the active workspace cleanly between frames (never while an
    // instrument or blueprint frame is in flight): tears down the previous
    // session, runner, providers, and blueprint page in cleanup() order,
    // rescans instruments for the new workspace, and opens the new session.
    void switch_workspace(const std::string& new_workspace, const std::string& from) {
#if CALIPER_WITH_BUILDER
        save_prompt_.instruments.reset();
        pending_demo_run_.clear();
        demo_launch_run_id_.clear();
        demo_launch_without_child_.reset();
        pending_mnist_script_run_ = false;
        page_run_again_.reset();
        page_run_again_failed_ = false;
        demo_runs_cache_.clear();
        if (from != "demo") {
            active_demo_.reset();
            demo_capture_ = {};
            demo_forks_attempted_.clear();
            program_host_.set_capture_blueprint({});
        }
#endif
        if (page_ == AppPage::Instrument && active_instrument_ >= 0) leave_instrument_page(active_instrument_);
        if (page_ == AppPage::Blueprint) leave_blueprint_page();
#if CALIPER_WITH_BUILDER
        home_instrument_title_.clear();
#endif

        pending_blueprint_open_.clear();
        pending_mnist_script_open_ = false;
        mnist_script_open_inflight_ = false;
        demo_open_inflight_ = false;
        new_requested_ = false;
        new_pending_ = false;
        pending_drops_.clear();
        drop_new_asked_ = false;
        drop_new_error_.clear();
        instruments_saved_ = 0;
        blueprint_entry_.clear();
        agent_blueprint_note_.clear();

        chat_->shutdown();
        // Detach the previous command gateway under Server::Impl::mu and drain
        // any queued layer requests (answering 404) while keeping the listening
        // socket bound so ephemeral --api-port 0 ports and api.json stay valid.
        // Detaching the old session clears GatewayCore::im under its mutex so any
        // already-held PendingCommand answers command.shutdown without touching
        // the closed session.
        api_.set_command_gateway(nullptr);
        session_->set_panel_renderer(nullptr);
        providers_.close(*session_);
#if CALIPER_WITH_BUILDER
        close_runner();
#endif
        approvals_->close();
        blueprint_page_->leave();
        blueprint_page_->shutdown();
        detach_live();
        session_->set_run_link(nullptr);
#if CALIPER_WITH_BUILDER
        session_->set_program_host(nullptr);
        session_->set_draw_host(nullptr);
        program_host_.reconcile({});
#endif
        session_ = std::make_unique<caliper_host::AppSession>(std::move(session_));

        // Join all host jobs before closing instruments so no worker thread can
        // touch freed instrument state (matching cleanup()).
        note_failed_jobs(caliper_host::host_job_system().views());
        caliper_host::host_job_system().cancel_all_and_join();

        workspace_dir_ = new_workspace;
        loader_->close_all();
        scan_instruments();

        blueprint_page_ = std::make_unique<caliper_host::BlueprintPage>();
        approvals_ = std::make_unique<caliper_host::ApprovalTray>();
        chat_ = std::make_unique<caliper_host::ChatPane>();

        caliper_host::AppSession::Options so = caliper_host::app_session_options(cl_, hidden_, nullptr);
        so.workspace = workspace_dir_;
        so.chosen = true;
        so.from = from;
        so.script.clear();
        so.results.clear();
        configure_workspace_session(std::move(so));
        session_->ensure_open();
    }
