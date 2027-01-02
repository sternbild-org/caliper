// Numeric plots draw series and histograms and track their axes and selected range.
// The frame thread reads samples from the value payload and reports changes to the host.
// A host switch command changes the axes without a return event. A panel with no samples draws no data.
#pragma once

#include "runtime/live/live_panel_events.h"

#include <caliper/embed.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct CaliperLiveViewsState;

namespace caliper_live_views {

struct View;

// The frame thread owns the plot buffers, axes and selected range of each panel.
class Plots {
public:
    // The stock histogram labels its vertical axis with the number of samples in a bin.
    static constexpr const char* kHistogramYLabel = "count";

    // The host sets switches without a return event.
    void set_follow(bool on);
    void set_log(bool on);
    void clear_plot_buffers();
    void request_plot_draw();
    void toggle_follow(const EventSink& sink, const std::string& name);
    void toggle_log(const EventSink& sink, const std::string& name);
    void reset_plot(const EventSink& sink, const std::string& name);
    static void draw_series(CaliperCore* core, CaliperLiveViewsState* S, View& v);
    static void draw_histogram(CaliperCore* core, CaliperLiveViewsState* S, View& v);

    // The page and the input driver read the switches and the half-open range of steps or bins.
    bool follow = true, log_y = false;
    int64_t sel_s0 = 0, sel_s1 = 0;

private:
    void change_follow(const EventSink& sink, const std::string& name, bool on);
    static void decimate_series(View& v, size_t buckets);
    static void before_plot(CaliperLiveViewsState* S, View& v);
    static void setup_zoom(const View& v);
    static void after_plot(CaliperLiveViewsState* S, View& v);
    void end_plot_input();
    static bool plot_gesture(CaliperLiveViewsState* S, View& v, double mx);

    std::vector<double> xs, ys;   // Series envelope or histogram centers.
    bool draw_dirty = true;
    bool fit_once = false;
    bool log_fit_now = false;     // Fit the log axis to positive values this frame.
    bool pan_pending = false;     // Apply the drag that stopped the axis fit next frame.
    float pan_dx = 0.0f, pan_dy = 0.0f;
    bool zoom_limits = false;
    double zoom_lim[4] = {};     // x0, x1, y0, y1
    float zoom_rate_saved = 0.0f;   // Restore the ImPlot wheel rate after the plot.
};

}  // namespace caliper_live_views
