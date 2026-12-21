// Import files from the window in drop order.
// CaliperApp owns the state. The frame thread handles errors within the app.
#pragma once

    // Files dropped on the window (GLFW's drop callback, or the hidden input
    // driver's drop step, which calls this the same way).
    void on_drop(std::vector<std::string> paths) {
        if (paths.empty()) return;
        if (!caliper_host::BlueprintPage::built()) {
            landing_.log("drop", std::to_string(paths.size()) + (paths.size() == 1 ? " file" : " files"),
                         "the builder is not in this build");
            return;
        }
        pending_drops_.push_back(std::move(paths));
    }

    // Once per frame: a new blueprint that waits for the session, then the files
    // dropped. On the blueprint page they go to its builder (build mode on); on
    // the landing the open blueprint's page opens first, or a new blueprint when none
    // is open; on the live page a new blueprint, beside the attached session's
    // live sources in the builder's Sources, unless the open blueprint has
    // unsaved changes, which takes the files as on the landing; the instrument
    // page keeps its windows and says so in Activity.
    void note_drops() {
        if (new_requested_ && !new_pending_) {
            if (session_->session() && !session_->worker_busy()) {
                if (blueprint_page_->request_new(*session_, pending_new_title_)) new_pending_ = true;
                new_requested_ = false;
            } else if (!session_->open_error().empty()) {
                landing_.log("new failed", pending_new_title_, session_->open_error());
                new_requested_ = false;
            }
        }
        if (pending_drops_.empty()) return;
        const std::vector<std::string>& paths = pending_drops_.front();
        const std::string what = paths.size() == 1 ? std::filesystem::path(paths[0]).filename().string()
                                                    : std::to_string(paths.size()) + " files";
        if (page_ == AppPage::Blueprint) {
            if (!session_->session() || session_->worker_busy() || blueprint_page_->importing()) return;   // wait
            std::string why;
            if (blueprint_page_->drop_files(*session_, paths, &why)) landing_.log("drop", what, "import");
            else landing_.log("drop refused", what, why);
            pending_drops_.erase(pending_drops_.begin());
            drop_new_asked_ = false;
            return;
        }
        if (page_ == AppPage::Landing || page_ == AppPage::Live) {
            session_->ensure_open();
            if (!session_->open_error().empty()) {
                landing_.log("drop refused", what, session_->open_error());
                pending_drops_.clear();
                return;
            }
            if (!session_->session() || session_->worker_busy() || new_requested_ || new_pending_) return;   // wait
            // One new blueprint per drop: when its blueprint.new failed (said in
            // Activity), the drop goes instead of asking again every frame.
            if (drop_new_asked_) {
                landing_.log("drop refused", what,
                             drop_new_error_.empty() ? std::string("no new blueprint was made") : drop_new_error_);
                pending_drops_.clear();
                drop_new_asked_ = false;
                drop_new_error_.clear();
                return;
            }
            const bool into_open = page_ == AppPage::Landing ? caliper_host::BlueprintPage::has_open_blueprint(*session_)
                                                             : caliper_host::BlueprintPage::has_unsaved_blueprint(*session_);
            if (into_open) {
                open_blueprint_page();
                blueprint_page_->set_build_mode(true);
            } else {
                new_blueprint("");
                drop_new_asked_ = true;
            }
            return;
        }
        landing_.log("drop refused", what, "open a blueprint to import files");
        pending_drops_.clear();
        drop_new_asked_ = false;
        drop_new_error_.clear();
    }
