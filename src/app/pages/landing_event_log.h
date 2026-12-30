// Keep the recent activity of the start screen in arrival order.
// The screen supplies the clock and draws the status bar and event window.
#pragma once

#include <string>
#include <vector>

// The frame thread owns the event history. Only ordinary events appear on Home.
class LandingEventLog {
public:
    enum class Kind { event, own };
    struct Line {
        double time_sec = 0.0;   // wall clock at log(), seconds since the epoch
        std::string event;
        std::string object;
        std::string detail;
        Kind kind = Kind::event;
    };

    void append(Line line);
    const std::vector<Line>& lines() const { return lines_; }
    // The next append can invalidate the returned pointer.
    const Line* newest_event() const;

private:
    std::vector<Line> lines_;
};
