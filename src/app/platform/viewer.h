// One viewer process owns one core. The main thread handles frames and
// reports startup failures. Only the stop flag crosses a signal boundary.
#pragma once
#include <caliper/embed.h>
#include <caliper/live.h>
#include <functional>
#include <string>

namespace caliper_viewer {
struct Options {
    std::string session;
    std::string url;           // --url: a wire protocol v3 stream link (holds the token)
    std::string data_root;     // --data-dir, else the default resolved before the core exists
    double exit_after = 0.0;
    bool stats = false;
    std::string latency_log;   // --latency-log <file>: every sample, "t_ns lat_ms" per line
    int width = 1280, height = 800;
    bool headless = false;
    std::string dump_dir;
    std::string probe_file;
};

extern Options g_opt;
extern CaliperCore* g_core;
extern unsigned long long g_input_events;
void viewer_log(void*, int level, const char* message);
CaliperLiveStatus live_status(int reset = 0);
std::string window_title();
std::string url_display(const std::string& url);
std::string make_private_root();
CaliperCore* make_core(const std::string& data_dir);
int attach_requested();
void print_stats(double elapsed);
void dump_views();
void install_stop_signals();
void run_frames(const std::function<bool()>& frame);

// Each window system supplies its event loop and memory counters.
int run_window();
void configure_stats();
void rss_mb(double* rss, double* footprint);
void offscreen_frame();
}  // namespace caliper_viewer
