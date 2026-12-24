// The frame thread serves Caliper API calls and hands pages to the browser.
// CaliperApp owns the server and returns errors to the caller.
#include "app/application/application.h"
#include "app/api/api_server.h"
#include "app/api/app_api.h"
#include "app/api/window_captures.h"
#include "app/builder/app_session.h"
#include "app/builder/blueprint_ui_driver.h"
#include "app/platform/open_url.h"
#include "app/shell/stderr_line.h"
#include "cli/cli.h"
#include "core/names_gen.h"
#include "protocol/base/app_paths.h"
#include "protocol/env_gen.h"
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#if CALIPER_WITH_BUILDER
#include "core/loaders/tensor.h"
#include "protocol/caliper_codes.gen.h"
#include "core/session/session.h"
#include <caliper/live_net.h>
#include <cstddef>
#include <utility>
#endif

namespace caliper_app {

// Caliper API (--api): listens until cleanup(). A failure to start is
// said on stderr and in Activity, and the app runs without it.
void CaliperApp::start_api(const caliper_host::CommandLine& cl) {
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

// Starts the API for `user` when it does not run, on a free port of
// 127.0.0.1 with new tokens and the API file, as --api does, and says so
// in Activity and on standard error; `started` gets its address then.
// An API the app started is the users' (api_for_chat_, api_for_browser_);
// one started with --api is left alone. False when it does not run.
bool CaliperApp::api_for(ApiUser user, std::string* started) {
    if (!start_api_here(user, started)) return false;
    if (api_started_here_) (user == ApiUser::chat ? api_for_chat_ : api_for_browser_) = true;
    return true;
}

// api_for() without taking the API: it starts it when it does not run,
// and the caller takes it once it knows it keeps it.
bool CaliperApp::start_api_here(ApiUser user, std::string* started) {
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

// Caliper API's calls of this frame (api/api_server.h). A capture waits
// for the read-back of a presented frame (captures_).
void CaliperApp::serve_api() {
#if CALIPER_WITH_BUILDER
    while (!launch_replies_.empty()) {
        auto& [ticket, reply] = launch_replies_.front();
        if (reply.wait_for(std::chrono::seconds::zero()) != std::future_status::ready) break;
        const auto result = reply.get();
        if (result.ok) api_.reply(ticket, 200, result.result().dump());
        else api_.reply_error(ticket, result.error.code == caliper_codes::kAppInstrumentNotFound ? 404 : 409,
                              result.error.message);
        launch_replies_.pop_front();
    }
#endif
    for (const caliper_api::Call& c : api_.take()) {
        switch (c.kind) {
            case caliper_api::Call::Kind::Instruments:
                api_.reply(c.ticket, 200, listed_instruments_json());
                break;
            case caliper_api::Call::Kind::Launch:
                api_launch(c);
                break;
            case caliper_api::Call::Kind::Capture:
                captures_.add(c.ticket, caliper_api::capture_content(c.origin));
                break;
            case caliper_api::Call::Kind::Audio:
                api_audio(c);
                break;
        }
    }
}

// GET /v0/audio?source=<id>&step=<step>: resolves raw float32 PCM from the
// active workspace's StepHistory on the frame thread so no race occurs with
// workspace switches or teardown.
void CaliperApp::api_audio(const caliper_api::Call& c) {
#if CALIPER_WITH_BUILDER
    caliper_builder::Session* bs = session_ ? session_->session() : nullptr;
    if (!bs) {
        api_.reply_error(c.ticket, 404, "no open workspace session");
        return;
    }
    auto found = bs->history().at(c.audio_source, c.audio_step);
    if (!found && c.audio_source.rfind("live:", 0) != 0) {
        found = bs->history().at("live:" + c.audio_source, c.audio_step);
    }
    if (!found) {
        api_.reply_error(c.ticket, 404, "audio clip not found");
        return;
    }
    const caliper_builder::TensorData& t = found->second;
    const std::uint32_t sr = t.sample_rate_hz();
    if (!t.valid() || sr < CALIPER_NET_AUDIO_MIN_RATE_HZ || sr > CALIPER_NET_AUDIO_MAX_RATE_HZ ||
        t.dtype() != caliper_builder::DType::f32 || t.rank() != 2 || t.shape()[0] < 1 ||
        (t.shape()[1] != 1 && t.shape()[1] != 2) || t.data() == nullptr) {
        api_.reply_error(c.ticket, 404, "source does not hold valid audio");
        return;
    }
    const std::uint64_t frames = static_cast<std::uint64_t>(t.shape()[0]);
    const std::uint64_t channels = static_cast<std::uint64_t>(t.shape()[1]);
    const std::uint64_t frame_bytes = channels * sizeof(float);
    if (frames > UINT64_MAX / frame_bytes) {
        api_.reply_error(c.ticket, 413, "audio clip exceeds maximum byte limit");
        return;
    }
    const std::uint64_t total_bytes = frames * frame_bytes;
    if (total_bytes > CALIPER_NET_RESOURCE_MAX_BYTES) {
        api_.reply_error(c.ticket, 413, "audio clip exceeds maximum byte limit");
        return;
    }
    if (t.nbytes() != total_bytes) {
        api_.reply_error(c.ticket, 404, "audio clip byte length disagrees with shape");
        return;
    }
    caliper_api::AudioClip clip;
    clip.sample_rate = static_cast<std::int32_t>(sr);
    clip.channels = static_cast<std::int32_t>(channels);
    clip.frames = static_cast<std::int64_t>(frames);
    clip.step = found->first;
    clip.pcm_bytes.assign(reinterpret_cast<const char*>(t.data()), static_cast<std::size_t>(total_bytes));
    api_.reply_audio(c.ticket, std::move(clip));
#else
    api_.reply_error(c.ticket, 404, "builder is not in this build");
#endif
}

// POST /v0/instruments/{id}/launch and the session's app.launch: opens
// that instrument's page as a click on its row does. The page shown goes
// first, as Home takes it: an instrument is torn down; an attached live
// session stays attached.
void CaliperApp::api_launch(const caliper_api::Call& c) {
#if CALIPER_WITH_BUILDER
    if (auto* s = session_->session()) {
        auto launch = caliper_host::instrument_command("app.launch", c.instrument_id, c);
        launch_replies_.emplace_back(c.ticket, s->queue().submit(std::move(launch)));
        return;
    }
#endif
    // The instrument route is also available before a session or in a library-only build.
    const caliper_host::LaunchOutcome o = launch_by_id(c.instrument_id, c);
    if (o.status == 200) api_.reply(c.ticket, 200, o.body);
    else api_.reply_error(c.ticket, o.status, o.body);
}

// A capture that cannot be served: the API's call gets the status, the
// session's capture.frame the reason.
void CaliperApp::capture_error(uint64_t t, int status, const std::string& why) {
    if (t == caliper_host::AppSession::kCaptureTicket) session_->capture_failed(why);
    else if (t == caliper_host::BlueprintUiDriver::kShotTicket) { if (blueprint_ui_) blueprint_ui_->shot_failed(why); }
    else api_.reply_error(t, status, why);
}

// The API's address as the status bar and Activity show it: 127.0.0.1:<port>.
std::string CaliperApp::api_address() const {
    const std::string url = api_.url();   // http://127.0.0.1:<port>/v0
    const size_t a = url.find("://");
    if (a == std::string::npos) return url;
    const size_t b = url.find('/', a + 3);
    return url.substr(a + 3, b == std::string::npos ? std::string::npos : b - a - 3);
}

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
std::string CaliperApp::open_in_browser(const std::string& instrument) {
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
    const std::optional<caliper_host::BrowserLink> link = api_.browser_link(instrument, &why);
    if (!link) return refuse(why);
    if (hook) {
        std::ofstream out(hook, std::ios::app);
        if (out) out << link->url() << "\n";
        out.close();
        if (!out) return refuse("the test hook's file cannot be written");
        caliper_host::StderrLine() << "[browser] the link of " << instrument << " on " << api_address() << " went to "
                  << caliper_env::kTestOpenUrl;
    } else if (!caliper_host::open_in_default_browser(*link, &why)) {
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
void CaliperApp::take_back_from_browser() {
    const bool open = api_.browser_session_open();
    api_.end_browser_session("the page came back to the app");
    if (!open) return;
    landing_.log("browser", "session ended", "the page came back to the app");
    std::cerr << "[browser] the browser session ended: the page came back to the app" << std::endl;
}

} // namespace caliper_app
