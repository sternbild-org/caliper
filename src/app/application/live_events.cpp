// Report live events and control results to the desktop.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/application.h"
#include "app/shell/stderr_line.h"
#include "runtime/embed/embed_core.h"
#include "runtime/live/live_attach.h"
#include "runtime/live/live_controls.h"
#include <string>
#if CALIPER_WITH_BUILDER
#include "core/session/event.h"
#include "core/session/session.h"
#include "runtime/live/live_views_state.h"
#include <cstring>
#include <nlohmann/json.hpp>
#include <utility>
#endif
#if defined(__APPLE__)
#include "runtime/live/live_net_source.h"
#endif

// The App keeps the display name for the Event Log and stderr through Detach.
std::string CaliperApp::live_display_text(const std::string& text, const std::string& fallback) const {
#ifdef __APPLE__
    if (auto* net = dynamic_cast<caliper_live::NetSource*>(caliper_live_stream(live_.core())))
        return net->display_text(text, fallback);
#endif
    return text.empty() ? fallback : text;
}

// What the live page's controls did (live_controls.h), one stderr line
// each like [live] attached, for headless runs and tests.
void CaliperApp::note_control_lines() {
    caliper_live::RunControls* rc = live_.controls();
    if (!rc) return;
    // A completed line can include a current, pending or accepted text value.
    for (const std::string& line : rc->take_log())
        caliper_host::StderrLine() << "[live] " << live_display_text(line, "control update (private)");
}

// The picks and selections a person makes in the live views outside a
// blueprint go to the agent's events.wait as events without a panel
// (design/instruments.md, Event Feeds). Each attachment has a core of its
// own, so the tap is set at each attach.
void CaliperApp::tap_live_events() {
#if CALIPER_WITH_BUILDER
    caliper_live_set_event_tap(live_.core(), [this](const caliper_live_views::LiveEvent& e) {
        caliper_builder::Session* s = session_->session();
        if (!s) return;
        caliper_builder::Event ev;
        ev.kind = std::strcmp(e.type, "pick") == 0 ? caliper_builder::EventKind::pick
                                                   : caliper_builder::EventKind::select;
        ev.view = e.view;
        ev.origin = "ui";
        ev.fields = nlohmann::json::parse(e.detail, nullptr, false);
        if (!ev.fields.is_object()) ev.fields = nlohmann::json::object();
        s->events().push(std::move(ev));
    });
#endif
}

// The attachment's transitions as Activity rows (and one stderr line
// each, like [autoattach], for headless runs): attached; session ended
// (the script exited or died, and the page keeps its last frames);
// detached (Detach, another session attached, or quitting).
void CaliperApp::note_live_events() {
    using Event = caliper_live::Attachment::Event;
    for (const Event ev : live_.take_events()) {
        const std::string pid = "pid " + std::to_string(live_pid_);
        const char* what = "";
        switch (ev) {
            case Event::Attached:
                what = "attached";
                landing_.log(what, live_script_, pid);
                tap_live_events();
                break;
            case Event::Ended:
                what = "session ended";
                landing_.log(what, live_script_, pid + " exited; last frames kept");
                if (page_ == AppPage::Live) set_live_title();
                break;
            case Event::Detached:
                what = "detached";
                landing_.log(what, live_script_, pid);
                live_url_.clear();
                break;
        }
        caliper_host::StderrLine() << "[live] " << what << ": " << live_script_ << " (" << pid << ")";
    }
}
