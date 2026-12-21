// Create or open a blueprint and apply the session reply.
// CaliperApp owns the state. The frame thread handles errors within the app.
#pragma once

    // New Instrument on the workspace page (F3, the "+" at the end of the
    // instrument tabs, and the empty project's action): a new instrument in
    // build mode, after "Save changes to <name>?" when the open one has
    // unsaved changes.
    void request_new_instrument() {
        save_prompt_.ask("new instrument", [this] { new_blueprint({}); });
    }

    // A launch of a blueprint-based instrument (a row, Enter, CALIPER_AUTOLAUNCH,
    // app.launch, POST /v0/instruments/{id}/launch): its blueprint is checked, then
    // one in the workspace opens through the session's instrument.open, from
    // the origin of who asked (`origin`: "ui" for the person's own launch,
    // else the app.launch's or the API token's, so that an agent's replacement
    // of unsaved changes waits on an approval card), as soon as the session is
    // open, and the page follows that command as for any origin; one found
    // elsewhere is drawn from its file without becoming the open blueprint. False,
    // with the reason in Activity, when its blueprint does not validate or its file
    // does not read.
    bool launch_blueprint_instrument(int idx, std::string* why, const caliper_api::CommandSource& source = {"ui"}) {
#if CALIPER_WITH_BUILDER
        if (const auto demo = demo_for_instrument(loader_->at(idx)); !demo.empty()) {
            request_launch_demo(demo, std::filesystem::path(loader_->at(idx).folder).filename().string(),
                                source.origin == "ui");
            return true;
        }
#endif
        const std::string name = loader_->at(idx).manifest.name;
        landing_.log("launch", name);
        landing_.select(idx);
        if (!loader_->check_blueprint(idx)) {
            *why = loader_->at(idx).status_text;
            landing_.log("launch failed", name, *why);
            return false;
        }
        session_->ensure_open();
        const std::string ws_id = workspace_instrument_id(loader_->at(idx));
        if (!ws_id.empty()) {
            pending_blueprint_open_ = ws_id;
            pending_blueprint_source_ = source;
            pending_mnist_script_open_ = false;
            return true;
        }
        if (page_ == AppPage::Instrument) leave_instrument_page(active_instrument_);
        if (!blueprint_page_->enter_file(*session_, loader_->at(idx).blueprint_path, why)) {
            landing_.log("launch failed", name, *why);
            return false;
        }
        landing_.log_own("open", blueprint_page_->title(), "blueprint");
        page_ = AppPage::Blueprint;
        glfwSetWindowTitle(window_, app_window_title(blueprint_page_->title()).c_str());
        mark_blueprint_entry(idx);
        return true;
    }

    void note_blueprint_open_answers() {
        std::string error;
        bool was_new = false;
        while (blueprint_page_->request_answered(&error, &was_new)) {
            const bool mnist_script = !was_new && std::exchange(mnist_script_open_inflight_, false);
#if CALIPER_WITH_BUILDER
            if (!error.empty() && !was_new &&
                (mnist_script || (demo_open_inflight_ && demo_launch_by_person_ && !pending_demo_run_.empty())))
                demo_launch_without_child_ = error;
#endif
            if (!was_new && (!mnist_script || pending_blueprint_open_.empty())) demo_open_inflight_ = false;
            if (error.empty()) continue;
            landing_.log(was_new ? "new failed" : "launch failed", was_new ? "blueprint.new" : "instrument.open", error);
#if CALIPER_WITH_BUILDER
            if (!was_new) {
                if (mnist_script && blueprint_ui_) {
                    // Queue and registry failures use command.*. A stale document
                    // returns history.conflict before instrument.open calls the loader.
                    const auto code = std::string_view(error).substr(0, error.find(':'));
                    if (code.rfind("command.", 0) != 0 && code != caliper_codes::kHistoryConflict)
                        blueprint_ui_->mnist_launch_refused();
                }
                if (!mnist_script || pending_mnist_script_run_) {
                    pending_demo_run_.clear();
                    pending_mnist_script_run_ = false;
                }
            }
#endif
            if (was_new) {
                new_pending_ = false;
                drop_new_error_ = error;   // a drop that asked for it says why it goes
            }
        }
    }

    // New Instrument on the workspace page, or a drop with no open blueprint: blueprint.new
    // from the ui origin once the session is open, with an id derived from
    // the title; note_blueprint_instruments() shows the page in build mode when it
    // succeeds.
    void new_blueprint(const std::string& title) {
        session_->ensure_open();
        pending_new_title_ = title.empty() ? std::string("Untitled") : title;
        new_requested_ = true;
        landing_.log("new", pending_new_title_, "blueprint");
    }
