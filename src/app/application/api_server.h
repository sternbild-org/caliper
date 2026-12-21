// Start Caliper API and track its clients.
// CaliperApp owns the state. The frame thread handles errors within the app.
#pragma once

    // Caliper API (--api): listens until cleanup(). A failure to start is
    // said on stderr and in Activity, and the app runs without it.
    void start_api(const caliper_host::CommandLine& cl) {
        std::string why;
        // The command endpoints serve the builder session's command layer; a
        // command opens the default workspace on first use. Set before the
        // server listens, so that no request finds it without one.
        api_.set_command_gateway(session_->command_gateway());
        // A capture reads the window's frame back where the renderer can
        // (Metal); elsewhere it is answered 501 with the reason.
        const std::string capture_unavailable =
            renderer_->window_capture_supported()
                ? std::string()
                : caliper_host::WindowCaptures::unsupported(renderer_->name());
        if (!api_.start(cl, capture_unavailable, caliper::app_data_location(), std::cout, &why)) {
            caliper_host::StderrLine() << "[api] not started: " << why;
            landing_.log("api not started", why);
            api_.set_command_gateway(nullptr);
            return;
        }
        landing_.log("api", api_.url());
    }

    // Who uses a Caliper API that the app started without --api: the side
    // chat's agent, or Open in browser.
    enum class ApiUser { chat, browser };

    // Starts the API for `user` when it does not run, on a free port of
    // 127.0.0.1 with new tokens and the API file, as --api does, and says so
    // in Activity and on standard error; `started` gets its address then.
    // An API the app started is the users' (api_for_chat_, api_for_browser_);
    // one started with --api is left alone. False when it does not run.
    bool api_for(ApiUser user, std::string* started) {
        if (!start_api_here(user, started)) return false;
        if (api_started_here_) (user == ApiUser::chat ? api_for_chat_ : api_for_browser_) = true;
        return true;
    }

    // api_for() without taking the API: it starts it when it does not run,
    // and the caller takes it once it knows it keeps it.
    bool start_api_here(ApiUser user, std::string* started) {
        if (!api_.running()) {
            caliper_host::CommandLine c = cl_;
            c.api_port = 0;
            start_api(c);
            if (api_.running()) {
                api_started_here_ = true;
                *started = api_address();
                const bool chat = user == ApiUser::chat;
                landing_.log("api started", *started, chat ? "for the side chat" : "for the browser");
                caliper_host::StderrLine() << (chat ? "[chat] " : "[browser] ") << caliper_names::kProductHttpApiTitle << " started on "
                          << *started << (chat ? " for the side chat" : " for the browser");
            }
        }
        return api_.running();
    }
