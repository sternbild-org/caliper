// Draw the status bar and keep the Event Log window state on the frame thread.
// The screen supplies the history and the short pending label for one draw.
#pragma once

#include "app/pages/landing_event_log.h"
#include "app/pages/landing_observations.h"
#include "runtime/instrument_host/instrument_loader.h"

#include <string>

class LandingStatusView {
public:
    struct Frame {
        const char* renderer_name;
        const caliper_host::InstrumentLoader* loader;
        const LandingEventLog& log;
        const std::string& pending;
        const float (&content_rect)[4];
        LandingObservations& observations;
    };

    const std::string& status_event() const { return status_event_; }
    void draw_status_bar(const Frame& ctx);

private:
    void draw_event_log(const Frame& ctx, float room);

    bool event_log_open_ = false;    // the Event Log window shows
    std::string status_event_;       // status_event(), set each frame
    float status_facts_w_ = 0.0f;    // the status bar's facts, measured last frame
};
