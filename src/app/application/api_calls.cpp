// Dispatch Caliper API requests on the frame thread.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/application.h"
#include "app/api/api_server.h"
#include "app/builder/app_session.h"
#include "app/builder/blueprint_ui_driver.h"
#include <cstdint>
#include <string>
#if CALIPER_WITH_BUILDER
#include "core/loaders/tensor.h"
#include "core/session/session.h"
#include <caliper/live_net.h>
#include <cstddef>
#include <utility>
#endif

// Caliper API's calls of this frame (api/api_server.h). A capture waits
// for the read-back of a presented frame (captures_).
void CaliperApp::serve_api() {
    for (const caliper_api::Call& c : api_.take()) {
        switch (c.kind) {
            case caliper_api::Call::Kind::Instruments:
                api_.reply(c.ticket, 200, listed_instruments_json());
                break;
            case caliper_api::Call::Kind::Launch:
                api_launch(c);
                break;
            case caliper_api::Call::Kind::Capture:
                captures_.add(c.ticket);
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
