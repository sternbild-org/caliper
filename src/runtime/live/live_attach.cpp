// live_attach.cpp: the session list and the hosted attachment of live_attach.h.
// Everything that touches the protocol goes through the live core (list_runs,
// caliper_core_live_*), so the Caliper app and caliper-viewer read and claim
// sessions by exactly the same rules.
#include "runtime/live/live_attach.h"

#include "caliper/live.h"
#include "runtime/embed/embed_core.h"
#include "runtime/live/live_activity.h"
#include "runtime/live/live_net_source.h"
#include "compute/live/live_shm.h"
#include "compute/live/live_stream_discovery.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <utility>

namespace caliper_live {

namespace {
constexpr uint64_t kRelistNs = 1000ull * 1000 * 1000;   // the list refreshes once a second
constexpr uint64_t kStatsNs = 1000ull * 1000 * 1000;    // fps / latency over the last second
}  // namespace

// ---- row text ------------------------------------------------------------------

std::string stream_run(const std::string& link, const std::string& session) {
    const auto address = link.substr(0, link.find('?'));
    return session.empty() ? address : address + "?session=" + session;
}

std::string state_text(const SessionEntry& e) {
    if (!e.stream_url.empty()) return "stream";   // caliper.serve(), listed while its server listens
    switch (session_state(e)) {
        case SessionState::Incompatible: return "protocol v" + std::to_string(e.protocol);
        case SessionState::Viewed:
            return e.viewer_pid > 0 ? "viewed by " + std::to_string(e.viewer_pid) : "viewed";
        case SessionState::Running:      return "running";
    }
    return "running";
}

std::string clock_time(uint64_t unix_ms) {
    if (!unix_ms) return "-";
    const time_t s = (time_t)(unix_ms / 1000);
    struct tm tmv{};
    localtime_r(&s, &tmv);
    char b[32];
    std::strftime(b, sizeof b, "%H:%M:%S", &tmv);
    return b;
}

std::string age_text(uint64_t unix_ms) {
    if (!unix_ms) return "";
    const uint64_t now = caliper_live::unix_ms();
    const uint64_t s = now > unix_ms ? (now - unix_ms) / 1000 : 0;
    char b[32];
    if (s < 60) std::snprintf(b, sizeof b, "%llus ago", (unsigned long long)s);
    else if (s < 3600) std::snprintf(b, sizeof b, "%llum ago", (unsigned long long)(s / 60));
    else std::snprintf(b, sizeof b, "%lluh ago", (unsigned long long)(s / 3600));
    return b;
}

std::string view_names(const SessionEntry& e) {
    if (e.views.empty()) return "none yet";
    std::string out;
    for (const auto& v : e.views) {
        if (!out.empty()) out += ", ";
        out += v;
    }
    return out;
}

// ---- SessionList ---------------------------------------------------------------

SessionList::SessionList(std::string root) : root_(std::move(root)) {}

bool SessionList::refresh(bool force) {
    const uint64_t t = now_ns();
    if (!force && listed_ns_ && t - listed_ns_ < kRelistNs) return false;
    listed_ns_ = t;
    // The shared-memory sessions, then the caliper.serve() streams, newest
    // first together.
    std::string err;
    std::vector<SessionEntry> runs, streams;
    const std::string r = root();
    const bool sessions_ok = list_runs(r, &runs, &err);
    sessions_ = std::move(runs);   // empty after a failed scan
    if (!list_streams(r, &streams, sessions_ok ? &err : nullptr)) streams.clear();
    if (sessions_ok && err.empty()) error_.clear();
    else error_ = err;
    for (SessionEntry& e : streams) sessions_.push_back(std::move(e));
    std::stable_sort(sessions_.begin(), sessions_.end(), [](const SessionEntry& a, const SessionEntry& b) {
        return a.start_unix_ms != b.start_unix_ms ? a.start_unix_ms > b.start_unix_ms : a.pid > b.pid;
    });
    return true;
}

int SessionList::find(const std::string& session) const {
    for (size_t i = 0; i < sessions_.size(); ++i)
        if (sessions_[i].session == session) return (int)i;
    return -1;
}

int SessionList::find_pid(int32_t pid) const {
    for (size_t i = 0; i < sessions_.size(); ++i)
        if (sessions_[i].pid == pid) return (int)i;
    return -1;
}

std::string SessionList::root() const { return data_root(root_.c_str()); }

// ---- Attachment ----------------------------------------------------------------

Attachment::Attachment() = default;
Attachment::~Attachment() {
    stream_ready_ = {};   // its owner ends with this object
    detach();
}

void Attachment::begin_stream(caliper_host::HostRenderer* renderer, const std::string& url, bool history,
                              std::function<bool()> producer_runs, StreamReady ready) {
    cancel_stream();
    std::string err;
    if (!renderer) err = "no renderer";
    else if (!renderer->native_device()) err = kStreamDeviceError;
    else opening_ = open_net_source(url, renderer->native_device(), &err, {}, producer_runs,
                                    history ? StreamStart::WindowWithHistory : StreamStart::Window);
    if (!opening_) return ready({}, std::move(err));
    producer_runs_ = std::move(producer_runs);
    stream_ready_ = std::move(ready);
}

void Attachment::poll_stream() {
    if (!opening_) return;
    const bool stopped = producer_runs_ && !producer_runs_();
    if (!stopped && !opening_->answered()) return;
    // The callback may detach the old core and collect its events here.
    auto ready = std::move(stream_ready_);
    auto source = std::move(opening_);
    producer_runs_ = {};
    if (stopped) return ready({}, "the process of the script has ended");
    std::string err;
    if (source->wait_ready(0, &err) == NetSource::Ready::Failed) return ready({}, std::move(err));
    ready(std::move(source), {});
}

void Attachment::cancel_stream() {
    opening_.reset();
    producer_runs_ = {};
    if (auto ready = std::exchange(stream_ready_, {})) ready({}, {});
}

bool Attachment::attach(caliper_host::HostRenderer* renderer, const std::string& session,
                        std::string* err) {
    return attach_with(renderer, &caliper_core_live_attach, session, kAttachPrefix, err);
}

bool Attachment::attach_url(caliper_host::HostRenderer* renderer, const std::string& url,
                            std::string* err, std::function<bool()> producer_runs) {
    return attach_with(renderer, &caliper_core_live_attach_url, url, kAttachUrlPrefix, err, std::move(producer_runs));
}

bool Attachment::attach_with(caliper_host::HostRenderer* renderer, const std::function<int(CaliperCore*, const char*)>& go,
                             const std::string& what, const char* prefix, std::string* err,
                             std::function<bool()> producer_runs) {
    if (core_) {
        *err = "already attached to '" + status_.session + "'; detach first";
        return false;
    }
    core_ = caliper_core_create_hosted(renderer);
    if (!core_) {
        *err = renderer ? "another Caliper core is live in this process (one per process)"
                        : "no renderer";
        return false;
    }
    core_->live_retention = retention_;
    core_->live_producer_runs = std::move(producer_runs);
    if (!go(core_, what.c_str())) {
        *err = reason(prefix);
        caliper_core_destroy_hosted(core_);
        core_ = nullptr;
        return false;
    }
    ended_ = false;
    refusal_.clear();
    window_ns_ = now_ns();
    activity_ = begin_viewer_activity("caliper: attached to a live session");
    refresh_status(/*reset_window=*/true);
    // A hub can answer before it has a producer for this session.
    unanswered_ = status_.pending;
    if (!unanswered_) events_.push_back(Event::Attached);
    return true;
}

int Attachment::poll() {
    if (!core_) return 0;
    const int n = caliper_core_live_poll(core_);
    if (n < 0) {   // the script refused the attach
        refusal_ = reason(kAttachPrefix);
        close();
        events_.push_back(Event::Refused);
        return 0;
    }
    const uint64_t t = now_ns();
    const bool reset = t - window_ns_ >= kStatsNs;
    if (reset) window_ns_ = t;
    refresh_status(reset);
    const auto* net = dynamic_cast<const NetSource*>(caliper_live_stream(core_));
    if (unanswered_ && !status_.pending) {
        unanswered_ = false;
        if (!net || status_.alive) events_.push_back(Event::Attached);
    }
    // A lost connection can resume. Only the source can distinguish
    // reconnection from a producer end.
    const bool ended = net ? net->attachment_state() == NetSource::AttachmentState::ended : !status_.alive;
    if (ended && !ended_) {
        ended_ = true;
        events_.push_back(Event::Ended);
    }
    return n;
}

RunControls* Attachment::controls() const { return core_ ? caliper_live_controls(core_) : nullptr; }

void Attachment::draw(float x, float y, float w, float h, float scale) {
    if (core_) caliper_core_hosted_frame(core_, x, y, w, h, scale);
}

void Attachment::detach() {
    cancel_stream();
    if (!core_) return;
    close();
    events_.push_back(Event::Detached);
}

// "live_attach: <why>": the reason without the call's prefix.
std::string Attachment::reason(const char* prefix) const {
    std::string why = caliper_core_last_error(core_);
    if (why.rfind(prefix, 0) == 0) why.erase(0, std::char_traits<char>::length(prefix));
    return why;
}

void Attachment::close() {
    // destroy_hosted detaches first: the views' imports are released while the
    // bridge still has its renderer, and the source unmaps, clearing the
    // heartbeat and the claims, so the script stops taking snapshots.
    caliper_core_destroy_hosted(core_);
    core_ = nullptr;
    end_viewer_activity(activity_);
    activity_ = nullptr;
    status_ = Status{};
    ended_ = false;
}

std::vector<Attachment::Event> Attachment::take_events() {
    std::vector<Event> out;
    out.swap(events_);
    return out;
}

void Attachment::refresh_status(bool reset_window) {
    CaliperLiveStatus st{};
    st.struct_size = sizeof st;
    if (!caliper_core_live_status(core_, &st, reset_window ? 1 : 0) || !st.attached) {
        status_ = Status{};
        return;
    }
    status_.attached = true;
    status_.pending = st.pending != 0;
    status_.alive = st.client_alive != 0;
    status_.lost = st.client_lost != 0;
    status_.session = st.session ? st.session : "";
    status_.script = st.script ? st.script : "";
    status_.pid = st.client_pid;
    status_.start_unix_ms = st.start_unix_ms;
    status_.views = st.views;
    status_.updates = st.updates;
    status_.rtt_ms = caliper_live_rtt_ms(core_);
    // The window statistics are read just before each reset, so the shown
    // values always cover the last full second.
    if (reset_window) {
        status_.fps = st.fps;
        status_.latency_ms = st.latency_ms_median;
    }
}

}  // namespace caliper_live
