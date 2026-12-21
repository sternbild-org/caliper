// Transfer control of an instrument to and from the browser.
// CaliperApp owns the state. The frame thread handles errors within the app.
#pragma once

    // Open in browser on the blueprint page: the saved instrument `instrument`
    // (its workspace id) in the person's default browser, at the blueprint page of
    // Caliper API with a single-use launch code, which the page exchanges for
    // the browser session (api_server.h, THE BROWSER SESSION). Without --api the API starts for
    // it as for the side chat, and stays until the app quits, since a page
    // open in a browser keeps reading. A hidden app opens no browser: it
    // writes the link to the file CALIPER_TEST_OPEN_URL names, and without
    // that refuses. Whatever can refuse the link is asked before the API
    // starts, and an API that this request alone started stops again when
    // no link is handed over. "" when the link went out, or why not. The
    // token is never written to Activity or standard error.
    std::string open_in_browser(const std::string& instrument) {
        const char* hook = hidden_ ? std::getenv(caliper_env::kTestOpenUrl) : nullptr;
        if (hidden_ && (!hook || !*hook)) {
            caliper_host::StderrLine() << "[browser] not opened: the app runs hidden, and " << caliper_env::kTestOpenUrl
                      << " names no file for the link";
            landing_.log("browser refused", instrument, "the app runs hidden");
            return "the app runs hidden";
        }
        std::string started, why;
        if (!caliper_host::AppApi::viewer_link_possible(instrument, &why)) {
            landing_.log("browser refused", instrument, why);
            return why;
        }
        const bool was_running = api_.running();
        if (!start_api_here(ApiUser::browser, &started))
            return std::string(caliper_names::kProductHttpApiTitle) + " did not start; see Activity";
        const auto refuse = [&](const std::string& reason) {
            landing_.log("browser refused", instrument, reason);
            // A launch code that no link carried out dies at once.
            api_.end_browser_session("no link was handed over");
            if (!was_running && api_started_here_ && !api_for_chat_ && !api_for_browser_ && api_.running()) {
                const std::string address = api_address();
                api_.stop();
                api_started_here_ = false;
                landing_.log("api stopped", address, "no link was handed over");
                caliper_host::StderrLine() << "[browser] " << caliper_names::kProductHttpApiTitle << " stopped on " << address
                          << ": no link was handed over";
            }
            return reason;
        };
        // A new link ends the browser session that an earlier link opened.
        const std::string url = api_.browser_link(instrument, &why);
        if (url.empty()) return refuse(why);
        if (hook) {
            std::ofstream out(hook, std::ios::app);
            if (out) out << url << "\n";
            out.close();
            if (!out) return refuse("the test hook's file cannot be written");
            caliper_host::StderrLine() << "[browser] the link of " << instrument << " on " << api_address() << " went to "
                      << caliper_env::kTestOpenUrl;
        } else if (!caliper_host::open_in_default_browser(url, &why)) {
            return refuse(why);
        } else {
            caliper_host::StderrLine() << "[browser] opened " << instrument << " on " << api_address();
        }
        // A link is out: the API is the browser's too, until the app quits.
        if (api_started_here_) api_for_browser_ = true;
        landing_.log("browser", instrument, api_address() + (hook ? " (test hook)" : ""));
        return {};
    }

    // The page comes back from the browser to the app: the browser session
    // ends, and its tokens are refused at once on every endpoint.
    // An unused link's launch code ends too. The app has no control for it
    // yet; the hidden app's test driver (`browser back`) calls it.
    void take_back_from_browser() {
        const bool open = api_.browser_session_open();
        api_.end_browser_session("the page came back to the app");
        if (!open) return;
        landing_.log("browser", "session ended", "the page came back to the app");
        std::cerr << "[browser] the browser session ended: the page came back to the app" << std::endl;
    }
