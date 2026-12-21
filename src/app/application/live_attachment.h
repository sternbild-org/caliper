// Attach a session or stream and restore the previous attachment on failure.
// CaliperApp owns the state. The frame thread handles errors within the app.
#pragma once

    // Detach on the live page, after the frame that drew its views: the
    // only way the person ends an attachment, apart from attaching another
    // session. The live page goes Home; the blueprint's live sources go offline.
    void detach_live() {
#if CALIPER_WITH_BUILDER
        pending_stream_.reset();
        stream_demo_ = false;
#endif
        live_.detach();
        providers_.detach(live_);
#if CALIPER_WITH_BUILDER
        live_managed_run_.clear();
#endif
        note_live_events();   // "detached"
        if (page_ == AppPage::Live) {
            page_ = AppPage::Landing;
            glfwSetWindowTitle(window_, app_window_title().c_str());
        }
    }

    // ---- Live page (F4 Attach to process) ---------------------------------

    // An attach while a session is attached: the attached one again shows
    // its live page; another replaces it, the attached one detached first
    // (one attachment at a time). True when the attach should go on.
    // One hosted core per process, so the attached session is detached
    // before another is tried; what it was is kept in `previous`, so that a
    // failed attach (a stale row, a refusal) can attach it again
    // (restore_previous), and nothing is lost.
    struct Previous {
        bool attached = false;
        bool stream_demo = false;
        std::string session, url, script, run;
#if CALIPER_WITH_BUILDER
        std::string managed_run;
#endif
        int32_t pid = 0;
    };

    bool make_room_for(const std::string& session, Previous* previous, bool keep_page = false) {
        if (!live_.attached()) return true;
        if (!session.empty() && session == live_.status().session) {
            if (!keep_page) show_live_page();
            return false;
        }
        previous->attached = true;
        previous->session = live_.status().session;
        previous->url = live_url_;
        previous->script = live_script_;
        previous->pid = live_pid_;
#if CALIPER_WITH_BUILDER
        previous->stream_demo = stream_demo_;
        stream_demo_ = false;
        if (session_->session()) previous->run = session_->session()->history().run();
        previous->managed_run.swap(live_managed_run_);
#endif
        live_.detach();
        note_live_events();   // "detached"
        return true;
    }

    // After a failed attach: the session that was attached before, attached
    // again, on the page shown now.
    void restore_previous(const Previous& p) {
        if (!p.attached) return;
        std::string err;
#if CALIPER_WITH_BUILDER
        providers_.connect(*session_, live_, program_host_, p.run);
#endif
        const bool ok = p.url.empty() ? live_.attach(renderer_.get(), p.session, &err)
                                      : live_.attach_url(renderer_.get(), p.url, &err);
        if (!ok) {
            landing_.log("attach failed", p.script, err);
            return;
        }
#if CALIPER_WITH_BUILDER
        live_managed_run_ = p.managed_run;
#endif
        caliper_live_views::set_look(live_.core(), house_view_look());
        const auto& st = live_.status();
        live_script_ = live_display_text(st.script, p.script);
        live_pid_ = st.pid ? st.pid : p.pid;
        live_url_ = p.url;
#if CALIPER_WITH_BUILDER
        stream_demo_ = p.stream_demo;
#endif
        note_live_events();   // "attached"
    }

    // The landing's Attach (and CALIPER_AUTOATTACH): attach through a hosted
    // core over this window's renderer and open the live page. A refusal (the
    // session went, another viewer holds it, no Metal device) stays on the
    // landing and says why in Activity.
    void attach_session(const std::string& token) {
        Previous previous;
        if (!make_room_for(token, &previous)) return;
        const int i = sessions_.find(token);
        const caliper_live::SessionEntry* e = i >= 0 ? &sessions_.sessions()[(size_t)i] : nullptr;
        std::string script = e && !e->script.empty() ? e->script : token;
        std::string err;
#if CALIPER_WITH_BUILDER
        providers_.connect(*session_, live_, program_host_, token);
#endif
        if (!live_.attach(renderer_.get(), token, &err)) {
            landing_.log("attach failed", script, err);
            caliper_host::StderrLine() << "[live] attach failed: " << script << ": " << err;
            restore_previous(previous);
            return;
        }
#if CALIPER_WITH_BUILDER
        page_run_again_failed_ = false;
#endif
        caliper_live_views::set_look(live_.core(), house_view_look());
        const auto& st = live_.status();
        live_script_ = st.script.empty() ? script : st.script;
        live_pid_ = st.pid ? st.pid : (e ? e->pid : 0);
        live_frame_t_ = 0.0;
        page_ = AppPage::Live;
        set_live_title();
        note_live_events();   // "attached"
    }

    // The attach pane's stream link (wire protocol v3, live_net_source.h):
    // attach through a hosted core as for a session; a refusal (nothing
    // listens, a wrong token) stays on the landing and says why in Activity.
    // The link holds the session token, so only the part before '?' is shown.
    void attach_stream(const std::string& link) {
        attach_stream(caliper_host::StreamAttachRequest{link});
    }

    void attach_stream(caliper_host::StreamAttachRequest request) {
#if CALIPER_WITH_BUILDER
        // Set Retention before the network source subscribes to its views.
        if (session_->opening() || session_->worker_busy() ||
            (!session_->session() && session_->open_error().empty())) {
            pending_stream_ = std::move(request);
            caliper_host::StderrLine() << "[live] stream request deferred";
            session_->ensure_open();
            return;
        }
#endif
        // Managed runs supply the blueprint panels without taking over their page.
        const bool keep_page = request.keeps_page(page_ == AppPage::Blueprint,
                                                   !pending_blueprint_open_.empty() || demo_open_inflight_);
        const auto& link = request.link;
        const std::string shown = link.substr(0, link.find('?'));
        // A listed stream's row is matched by its session id; a pasted link
        // to the attached stream itself shows its page too.
        const int i = [&] {
            for (size_t k = 0; k < sessions_.sessions().size(); ++k)
                if (sessions_.sessions()[k].stream_url == link) return (int)k;
            return -1;
        }();
        if (live_.attached() && link == live_url_) {
            if (!keep_page) show_live_page();
            return;
        }
        Previous previous;
        if (!make_room_for(i >= 0 ? sessions_.sessions()[(size_t)i].session : std::string(), &previous, keep_page))
            return;
        std::string err;
#if CALIPER_WITH_BUILDER
        const auto managed = runner_ ? runner_->run_for_stream(link) : std::string();
        providers_.connect(*session_, live_, program_host_, managed.empty() ? shown : managed);
#endif
        if (!live_.attach_url(renderer_.get(), link, &err)) {
#if CALIPER_WITH_BUILDER
            if (request.intent == caliper_host::StreamAttachIntent::Demo) stream_demo_ = false;
            if (!managed.empty() && page_run_again_ && *page_run_again_ == managed) {
                page_run_again_.reset();
                page_run_again_failed_ = true;
            }
#endif
            landing_.log("attach failed", shown, err);
            caliper_host::StderrLine() << "[live] attach failed: " << shown << ": " << err;
            restore_previous(previous);
            return;
        }
#if CALIPER_WITH_BUILDER
        live_managed_run_ = managed;
        page_run_again_failed_ = false;
#endif
        caliper_live_views::set_look(live_.core(), house_view_look());
        const auto& st = live_.status();
        live_script_ = live_display_text(st.script, st.session.empty() ? shown : st.session);
        live_pid_ = st.pid;
        live_url_ = link;
#if CALIPER_WITH_BUILDER
        stream_demo_ = request.intent == caliper_host::StreamAttachIntent::Demo;
#endif
        live_frame_t_ = 0.0;
        if (!keep_page) page_ = AppPage::Live;
        if (page_ == AppPage::Live) set_live_title();
        note_live_events();   // "attached"
    }

    void autoattach() {
        sessions_.refresh();
        const int i = sessions_.find_pid(autoattach_pid_);
        if (i < 0) return;
        const caliper_live::SessionEntry& e = sessions_.sessions()[(size_t)i];
        if (!caliper_live::can_attach(e)) return;
        autoattach_pid_ = 0;
        const std::string token = e.session;
        caliper_host::StderrLine() << "[autoattach] " << token;
        landing_.log("autoattach", token);
        if (!e.stream_url.empty()) attach_stream(e.stream_url);   // a caliper.serve() stream
        else attach_session(token);
    }
