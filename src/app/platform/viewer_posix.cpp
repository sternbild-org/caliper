// The main thread owns the session and publishes each dump after its payload.
// A missing session fails before a window exists. Both window systems use
// the same offscreen core and copy counters.
#include "app/platform/viewer.h"
#include "compute/live/platform/publication_word.h"
#include "compute/live/live_clock.h"
#include "protocol/net/json.h"
#include <chrono>
#include "protocol/net/ws.h"
#include <caliper/live_views.h>

#include "runtime/embed/embed_core.h"      // the attached stream and its round-trip time
#include "runtime/embed/render_stats.h"   // copy counters and frame statistics (host-internal)
#include "protocol/env_gen.h"
#include "core/names_gen.h"
#include <signal.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <cerrno>
#include <time.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace caliper_viewer {
CaliperCore* g_core = nullptr;
Options g_opt;
unsigned long long g_input_events = 0;

void viewer_log(void*, int level, const char* msg) {
    static const char* kTag[] = {"debug", "info", "warn", "error"};
    if (level < 1) return;
    std::fprintf(stderr, "[caliper-viewer] %s: %s\n", kTag[(level >= 0 && level <= 3) ? level : 1], msg);
}

CaliperLiveStatus live_status(int reset) {
    CaliperLiveStatus st{};
    st.struct_size = sizeof st;
    caliper_core_live_status(g_core, &st, reset);
    return st;
}

// Renderer path / imported of a view: the typed live view first, the v1.2
// view of the same name otherwise.
static void view_path(const char* name, std::string* path, int* imported) {
    CaliperLiveViewInfo li{};
    li.struct_size = sizeof li;
    if (caliper_core_live_view_info(g_core, name, &li) == 1 && li.path) {
        *path = li.path;
        *imported = li.imported;
        return;
    }
    CaliperViewInfo vi{};
    vi.struct_size = sizeof vi;
    if (caliper_core_view_info(g_core, name, &vi) == 1) {
        *path = vi.path;
        *imported = vi.imported;
        return;
    }
    *path = "-";
    *imported = 0;
}

void print_stats(double t) {
    // Per-view counters first: the overall status call below resets the window.
    CaliperLiveStatus st = live_status(0);
    if (!st.attached) {
        std::fprintf(stderr, "[caliper-viewer] stats t=%.1f attached=0 picker=%d sessions=%d\n", t, st.picker,
                     st.sessions_listed);
        return;
    }
    std::string per;
    for (int i = 0; i < st.views; ++i) {
        CaliperLiveViewStatus vs{};
        vs.struct_size = sizeof vs;
        if (!caliper_core_live_view_status(g_core, i, &vs)) continue;
        std::string path = "-";
        int imported = 0;
        if (vs.apply && vs.apply[0]) view_path(vs.name, &path, &imported);   // applied at least once
        caliper_stats::ViewCopies vc{};
        caliper_stats::view_copies(g_core, vs.name, &vc);
        char buf[640];
        std::snprintf(buf, sizeof buf,
                      " %s:upd=%llu,seq=%llu,skipped=%llu,dropped=%llu,path=%s,imported=%d,copies=%llu,"
                      "copy_bytes=%llu%s%s",
                      vs.name, (unsigned long long)vs.window_updates, (unsigned long long)vs.seq,
                      (unsigned long long)vs.skipped, (unsigned long long)vs.client_dropped, path.c_str(),
                      imported, (unsigned long long)vc.total.copies, (unsigned long long)vc.total.bytes,
                      vs.error[0] ? ",error=" : "", vs.error);
        per += buf;
    }
    // The core's copies per frame and the renderer's frame statistics over the
    // same window (both reset here, like the status window below).
    std::string render;
    caliper_stats::FrameCopies fc{};
    if (caliper_stats::frame_copies(g_core, &fc, true)) {
        char buf[160];
        std::snprintf(buf, sizeof buf, " copies=%llu copy_bytes=%llu copy_frames=%llu",
                      (unsigned long long)fc.window.copies, (unsigned long long)fc.window.bytes,
                      (unsigned long long)fc.window_frames);
        render += buf;
    }
    render += " now_ns=" + std::to_string(caliper_live::now_ns());
    caliper_host::HostRenderer::FrameStats fs;
    if (caliper_stats::frame_stats(g_core, &fs, true)) {
        char buf[640];
        std::snprintf(buf, sizeof buf,
                      " frame_ms_p50=%.3f frame_ms_p99=%.3f frame_ms_max=%.3f gpu_update_ms_p50=%.4f "
                      "gpu_update_ms_p99=%.4f gpu_update_n=%llu gpu_draw_ms_p50=%.4f gpu_draw_ms_p99=%.4f "
                      "gpu_draw_n=%llu gpu_frame_ms_p50=%.4f gpu_frame_ms_p99=%.4f gpu_frame_n=%llu",
                      fs.frame_ms_p50, fs.frame_ms_p99, fs.frame_ms_max, fs.update_gpu_ms_p50,
                      fs.update_gpu_ms_p99, (unsigned long long)fs.update_gpu_n, fs.draw_gpu_ms_p50,
                      fs.draw_gpu_ms_p99, (unsigned long long)fs.draw_gpu_n, fs.frame_gpu_ms_p50,
                      fs.frame_gpu_ms_p99, (unsigned long long)fs.frame_gpu_n);
        render += buf;
        for (const auto& kv : fs.updates) render += " upd_" + kv.first + "=" + std::to_string(kv.second);
    }
    const bool stream = caliper_live_stream(g_core) != nullptr;
    if (!stream && !g_opt.latency_log.empty()) {
        const size_t n = caliper_core_live_window_latencies(g_core, nullptr, nullptr, 0);
        std::vector<uint64_t> ts(n);
        std::vector<double> ms(n);
        caliper_core_live_window_latencies(g_core, ts.data(), ms.data(), n);
        if (FILE* f = std::fopen(g_opt.latency_log.c_str(), "a")) {
            for (size_t i = 0; i < n; ++i) std::fprintf(f, "%llu %.4f\n", (unsigned long long)ts[i], ms[i]);
            std::fclose(f);
        }
    }
    st = live_status(1);
    char timing[160] = {};
    if (stream) {
        if (const auto rtt = caliper_live_rtt_ms(g_core))
            std::snprintf(timing, sizeof timing, " rtt_ms=%.3f", *rtt);
    } else {
        std::snprintf(timing, sizeof timing, " lat_ms_median=%.3f lat_ms_p95=%.3f lat_ms_max=%.3f lat_n=%llu",
                      st.latency_ms_median, st.latency_ms_p95, st.latency_ms_max,
                      (unsigned long long)st.latency_samples);
    }
    double rss = 0, fp = 0;
    rss_mb(&rss, &fp);
    std::fprintf(stderr,
                 "[caliper-viewer] stats t=%.1f fps=%.1f frames=%llu updates=%llu%s skipped=%llu client_dropped=%llu "
                 "errors=%llu client=%s rss_mb=%.1f footprint_mb=%.1f input_events=%llu views=%d pending=%d%s%s\n",
                 t, st.fps, (unsigned long long)st.window_frames, (unsigned long long)st.window_updates,
                 timing, (unsigned long long)st.skipped,
                 (unsigned long long)st.client_dropped, (unsigned long long)st.errors,
                 st.client_alive ? "alive" : "exited", rss, fp, g_input_events, st.views, st.pending,
                 render.c_str(), per.c_str());
}

// --dump-dir: write each view whose seq changed since the last dump.
static std::map<std::string, uint64_t> g_dumped;

static bool write_atomic(const std::string& path, const void* data, size_t n) {
    const std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(data, 1, n, f) == n;
    return std::fclose(f) == 0 && ok && std::rename(tmp.c_str(), path.c_str()) == 0;
}

void dump_views() {
    if (g_opt.dump_dir.empty()) return;
    const CaliperLiveStatus st = live_status(0);
    if (!st.attached) return;
    for (int i = 0; i < st.views; ++i) {
        CaliperLiveViewStatus vs{};
        vs.struct_size = sizeof vs;
        if (!caliper_core_live_view_status(g_core, i, &vs) || vs.seq == 0) continue;
        const std::string name = vs.name;
        if (g_dumped[name] == vs.seq) continue;
        CaliperLiveViewInfo li{};
        li.struct_size = sizeof li;
        if (caliper_core_live_view_info(g_core, name.c_str(), &li) != 1) continue;
        const std::string base = g_opt.dump_dir + "/" + caliper_net::url_encode(name);
        bool ok = false;
        const char* ext = "";
        if (vs.kind == CALIPER_LIVE_KIND_SERIES || vs.kind == CALIPER_LIVE_KIND_HISTOGRAM) {
            size_t count = 0;
            caliper_core_live_view_values(g_core, name.c_str(), nullptr, 0, &count);
            std::vector<float> v(count);
            ok = caliper_core_live_view_values(g_core, name.c_str(), v.data(), v.size(), &count) == 1 &&
                 write_atomic(base + ".f32", v.data(), count * sizeof(float));
            ext = "f32";
        } else if (li.width > 0 && li.height > 0) {
            std::vector<uint8_t> px((size_t)li.width * li.height * 4);
            ok = caliper_core_live_view_readback(g_core, name.c_str(), px.data(), px.size()) == 1 &&
                 write_atomic(base + ".rgba", px.data(), px.size());
            ext = "rgba";
        }
        if (!ok) continue;
        std::string path;
        int imported = 0;
        view_path(name.c_str(), &path, &imported);
        auto info = caliper_net::Json::object();
        info.set("seq", vs.seq);
        info.set("kind", static_cast<int>(vs.kind));
        info.set("width", li.width);
        info.set("height", li.height);
        info.set("count", li.count);
        info.set("path", path);
        info.set("imported", imported);
        info.set("file", caliper_net::url_encode(name) + "." + ext);
        info.set("apply", vs.apply);
        const auto json = info.dump() + "\n";
        if (write_atomic(base + ".json", json.data(), json.size())) {
            g_dumped[name] = vs.seq;
            std::fprintf(stderr, "[caliper-viewer] published %s %llu\n",
                         caliper_net::url_encode(name).c_str(), (unsigned long long)vs.seq);
        }
    }
}

std::string window_title() {
    const auto status = live_status();
    std::string title(caliper_names::kProductViewerTitle);
    if (!status.attached) return title + ": live sessions";
    const char* script = status.script && *status.script ? status.script : status.session;
    title += ": " + std::string(script ? script : "") + " (" + std::to_string(status.client_pid) + ")";
    if (!status.client_alive) title += " - session ended";
    else if (status.pending) title += " - starting";
    return title;
}

// The stream link without its query (the token), for messages.
std::string url_display(const std::string& url) { return url.substr(0, url.find('?')); }

// Attach to --url or --session. 1 ok.
int attach_requested() {
    if (!g_opt.url.empty()) return caliper_core_live_attach_url(g_core, g_opt.url.c_str());
    return caliper_core_live_attach(g_core, g_opt.session.c_str());
}

// One line per view: what this viewer received.
static void print_received() {
    const CaliperLiveStatus st = live_status(0);
    std::fprintf(stderr, "[caliper-viewer] received session=%s script=%s pid=%d alive=%d views=%d updates=%llu\n",
                 st.session ? st.session : "", st.script ? st.script : "", st.client_pid, st.client_alive, st.views,
                 (unsigned long long)st.updates);
    static const char* kKind[] = {"none", "heatmap", "image", "points", "series", "histogram"};
    for (int i = 0; i < st.views; ++i) {
        CaliperLiveViewStatus vs{};
        vs.struct_size = sizeof vs;
        if (!caliper_core_live_view_status(g_core, i, &vs)) continue;
        std::fprintf(stderr, "[caliper-viewer] received view=%s kind=%s updates=%llu seq=%llu series=%llu%s%s\n",
                     vs.name, vs.kind <= 5 ? kKind[vs.kind] : "?", (unsigned long long)vs.updates,
                     (unsigned long long)vs.seq, (unsigned long long)vs.series_total, vs.error[0] ? " error=" : "",
                     vs.error);
    }
}

// Exit 2 before any window when --session names nothing: no control segment
// and no session file for that token.
static bool session_known(const std::string& token) {
    const std::string ctl = "/" + token + "-ctl";
    const int fd = shm_open(ctl.c_str(), O_RDONLY, 0);
    if (fd >= 0) { close(fd); return true; }
    const int n = caliper_live_list_sessions_in(g_opt.data_root.c_str(), nullptr, 0);
    if (n <= 0) return false;
    std::vector<CaliperLiveSessionInfo> v((size_t)n);
    for (auto& e : v) e.struct_size = sizeof e;
    const int m = caliper_live_list_sessions_in(g_opt.data_root.c_str(), v.data(), (int)v.size());
    for (int i = 0; i < m && i < (int)v.size(); ++i)
        if (token == v[(size_t)i].session) return true;
    return false;
}
// A viewer only removes its own data. The allocator chooses a unique name.
std::string make_private_root() {
    std::error_code error;
    auto root = std::filesystem::temp_directory_path(error);
    if (error) return {};
    auto pattern = (root / "caliper-viewer-XXXXXX").string();
    return mkdtemp(pattern.data()) ? pattern : std::string();
}

CaliperCore* make_core(const std::string& data_dir) {
    CaliperCoreDesc desc{};
    desc.struct_size = sizeof desc;
    desc.renderer = CALIPER_RENDERER_DEFAULT;
    desc.data_dir = data_dir.empty() ? nullptr : data_dir.c_str();
    desc.log_fn = &viewer_log;
    return caliper_core_create(&desc);
}

static volatile sig_atomic_t stopped = 0;
static void on_stop(int) { stopped = 1; }
void install_stop_signals() {
    // Leave SA_RESTART clear so a stop interrupts the publication wait.
    struct sigaction action{};
    sigemptyset(&action.sa_mask);
    action.sa_handler = on_stop;
    sigaction(SIGTERM, &action, nullptr);
    sigaction(SIGINT, &action, nullptr);
}
static bool stop_requested() { return stopped != 0; }

void run_frames(const std::function<bool()>& frame) {
    const auto start = std::chrono::steady_clock::now();
    auto last = start;
    using namespace std::chrono;
    // --stats specifies a two-second reporting window. Renew the heartbeat
    // at half its lease to leave one interval for a delayed frame.
    constexpr auto window = seconds(2);
    constexpr auto renewal = nanoseconds(CALIPER_LIVE_ATTACH_WINDOW_NS) / 2;
    while (!stop_requested()) {
        auto deadline = steady_clock::now() + renewal;
        if (g_opt.headless) caliper_live::arm_publication(caliper_live_publication_word(g_core));
        if (!frame() || stop_requested()) break;
        const auto now = steady_clock::now();
        const double elapsed = std::chrono::duration<double>(now - start).count();
        if (g_opt.stats && now - last >= window) {
            print_stats(elapsed);
            last = now;
        }
        if (g_opt.exit_after > 0 && elapsed >= g_opt.exit_after) break;
        if (g_opt.headless) {
            if (g_opt.stats) deadline = std::min(deadline, last + window);
            if (g_opt.exit_after > elapsed && duration<double>(g_opt.exit_after - elapsed) < renewal)
                deadline = std::min(deadline, now + ceil<steady_clock::duration>(duration<double>(g_opt.exit_after - elapsed)));
            caliper_live::wait_publication(caliper_live_publication_word(g_core), deadline);
        }
    }
    if (g_opt.stats) print_stats(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
}

static int run_headless() {
    const auto dir = make_private_root();
    if (dir.empty()) return 3;
    g_core = make_core(dir);
    if (!g_core) {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::fprintf(stderr, "[caliper-viewer] core create failed\n");
        return 3;
    }
    CaliperCanvasDesc canvas{};
    canvas.struct_size = sizeof canvas;
    canvas.mode = CALIPER_CANVAS_OFFSCREEN;
    canvas.width = g_opt.width;
    canvas.height = g_opt.height;
    canvas.content_scale = 1.0f;
    int rc = 0;
    if (!caliper_core_attach_canvas(g_core, nullptr, &canvas)) {
        std::fprintf(stderr, "[caliper-viewer] no GPU for an offscreen canvas: %s\n", caliper_core_last_error(g_core));
        rc = 3;
    } else if (!attach_requested()) {
        std::fprintf(stderr, "[caliper-viewer] %s\n", caliper_core_last_error(g_core));
        rc = 2;
    } else {
        caliper_core_live_poll(g_core);
        std::fprintf(stderr, "[caliper-viewer] ready pid=%d headless session=%s\n", (int)getpid(),
                     !g_opt.url.empty() ? url_display(g_opt.url).c_str() : g_opt.session.c_str());
        run_frames([] { offscreen_frame(); return true; });
        print_received();
    }
    caliper_core_shutdown(g_core);
    g_core = nullptr;
    if (!dir.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    return rc;
}

static void usage() {
    std::fprintf(stderr, "%.*s: standalone live session viewer\n"
                         "usage: caliper-viewer [--session <token> | --url <link>] [--data-dir <root>] "
                         "[--exit-after <seconds>] [--stats] [--size <w>x<h>] [--latency-log <file>] "
                         "[--headless --dump-dir <dir>] [--probe-file <file>]\n",
                 static_cast<int>(caliper_names::kProductViewerTitle.size()),
                 caliper_names::kProductViewerTitle.data());
}

}  // namespace caliper_viewer

int main(int argc, const char* argv[]) {
    using namespace caliper_viewer;
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : nullptr; };
        if (!std::strcmp(a, "--session")) {
            const char* v = next(); if (!v) { usage(); return 64; } g_opt.session = v;
        } else if (!std::strcmp(a, "--url")) {
            const char* v = next(); if (!v) { usage(); return 64; } g_opt.url = v;
        } else if (!std::strcmp(a, "--data-dir")) {
            const char* v = next(); if (!v) { usage(); return 64; } g_opt.data_root = v;
        } else if (!std::strcmp(a, "--exit-after")) {
            const char* v = next(); if (!v) { usage(); return 64; } g_opt.exit_after = std::atof(v);
        } else if (!std::strcmp(a, "--stats")) {
            g_opt.stats = true;
        } else if (!std::strcmp(a, "--latency-log")) {
            const char* v = next(); if (!v) { usage(); return 64; } g_opt.latency_log = v; g_opt.stats = true;
        } else if (!std::strcmp(a, "--size")) {
            const char* v = next();
            if (!v || std::sscanf(v, "%dx%d", &g_opt.width, &g_opt.height) != 2) { usage(); return 64; }
        } else if (!std::strcmp(a, "--headless")) {
            g_opt.headless = true;
        } else if (!std::strcmp(a, "--dump-dir")) {
            const char* v = next(); if (!v) { usage(); return 64; } g_opt.dump_dir = v;
        } else if (!std::strcmp(a, "--probe-file")) {
            const char* v = next(); if (!v) { usage(); return 64; } g_opt.probe_file = v;
        } else if (!std::strcmp(a, "--help") || !std::strcmp(a, "-h")) {
            usage(); return 0;
        } else {
            std::fprintf(stderr, "caliper-viewer: unknown argument '%s'\n", a);
            usage();
            return 64;
        }
    }
    // Resolve the session-file root now: the core's private data_dir override
    // (below) would otherwise redirect caliper::app_data_dir().
    if (g_opt.data_root.empty()) g_opt.data_root = caliper_live_data_root();
    setenv(caliper_env::kDataDir, g_opt.data_root.c_str(), 1);   // every later default lookup agrees
    if (!g_opt.session.empty() && !g_opt.url.empty()) {
        std::fprintf(stderr, "caliper-viewer: give --session or --url, not both\n");
        return 64;
    }
    // --stats turns on the renderer's frame statistics before the core exists.
    if (g_opt.stats) configure_stats();
    if (g_opt.headless && g_opt.session.empty() && g_opt.url.empty()) {
        std::fprintf(stderr, "caliper-viewer: --headless needs --session or --url\n");
        return 64;
    }
    if (!g_opt.session.empty() && !session_known(g_opt.session)) {
        // Fail before any window appears when there is no such session.
        std::fprintf(stderr, "[caliper-viewer] no live session '%s' (no control segment, no session file under %s/live)\n",
                     g_opt.session.c_str(), g_opt.data_root.c_str());
        return 2;
    }
    if (g_opt.headless) {
        install_stop_signals();
        return run_headless();
    }
    return run_window();
}
