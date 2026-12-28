#pragma once
// An offscreen embed core for the tests of the network stream, and what a test reads back from it.
#include "gpu_skip.h"
#include "live_net_producer.h"
#include "test_wait.h"

#include "protocol/net/wire.h"
#include "runtime/tensor_bridge/tensor_bridge.h"

#include <caliper/embed.h>
#include <caliper/live.h>
#include <caliper/live_views.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace live_net_test {

namespace wire = caliper_net::wire;

// The core's log lines (CaliperCoreDesc::log_fn), for a test that waits on one.
struct LogLines {
    std::mutex mu;
    std::vector<std::string> lines;
    static void fn(void* self, int, const char* m) {
        auto* l = static_cast<LogLines*>(self);
        std::lock_guard<std::mutex> g(l->mu);
        l->lines.push_back(m);
    }
    bool has(const std::string& s) {
        std::lock_guard<std::mutex> g(mu);
        for (const auto& x : lines)
            if (x.find(s) != std::string::npos) return true;
        return false;
    }
};

inline CaliperCore* net_core(int W, int H, std::string* why, LogLines* log = nullptr) {
    CaliperCoreDesc d{};
    d.struct_size = sizeof d;
    d.renderer = CALIPER_RENDERER_DEFAULT;
    if (log) {
        d.log_fn = &LogLines::fn;
        d.userdata = log;
    }
    CaliperCore* core = caliper_core_create(&d);
    REQUIRE(core != nullptr);
    CaliperCanvasDesc c{};
    c.struct_size = sizeof c;
    c.mode = CALIPER_CANVAS_OFFSCREEN;
    c.width = W;
    c.height = H;
    c.content_scale = 1.0f;
    if (caliper_test::force_no_gpu() || !caliper_core_attach_canvas(core, nullptr, &c)) {
        *why = caliper_core_last_error(core);
        caliper_core_shutdown(core);
        return nullptr;
    }
    return core;
}

// Shuts the core of a case down when the case ends, also when a failed REQUIRE ends it early. A process
// holds one core at a time (caliper_core_create), thus a core that a failed case left alive made every
// later case fail at its create.
struct CoreGuard {
    CaliperCore* core;
    explicit CoreGuard(CaliperCore* c) : core(c) {}
    CoreGuard(const CoreGuard&) = delete;
    CoreGuard& operator=(const CoreGuard&) = delete;
    ~CoreGuard() { close(); }
    void close() {
        if (core) caliper_core_shutdown(core);
        core = nullptr;
    }
};

inline CaliperLiveStatus status(CaliperCore* core) {
    CaliperLiveStatus st{};
    st.struct_size = sizeof st;
    caliper_core_live_status(core, &st, 0);
    return st;
}

inline CaliperLiveViewStatus view_status(CaliperCore* core, const std::string& name) {
    const CaliperLiveStatus st = status(core);
    for (int i = 0; i < st.views; ++i) {
        CaliperLiveViewStatus vs{};
        vs.struct_size = sizeof vs;
        if (caliper_core_live_view_status(core, i, &vs) && name == vs.name) return vs;
    }
    CaliperLiveViewStatus none{};
    none.name = "";
    none.error = "";
    return none;
}

inline CaliperLiveViewInfo view_info(CaliperCore* core, const char* name) {
    CaliperLiveViewInfo vi{};
    vi.struct_size = sizeof vi;
    caliper_core_live_view_info(core, name, &vi);
    return vi;
}

inline std::vector<float> values(CaliperCore* core, const char* name) {
    size_t n = 0;
    caliper_core_live_view_values(core, name, nullptr, 0, &n);
    std::vector<float> v(n);
    if (n) caliper_core_live_view_values(core, name, v.data(), v.size(), &n);
    return v;
}

inline std::vector<uint8_t> readback(CaliperCore* core, const char* name, int W, int H) {
    std::vector<uint8_t> px((size_t)W * H * 4, 0);
    if (!caliper_core_live_view_readback(core, name, px.data(), px.size())) px.clear();
    return px;
}

inline std::vector<uint8_t> map_ref(const std::vector<float>& v, int W, int H, int32_t cm, float lo, float hi) {
    std::vector<uint8_t> out((size_t)W * H * 4);
    caliper_host::map_f32_to_rgba8(v.data(), W, H, caliper_host::colormap_lut(cm), lo, hi, out.data());
    return out;
}

// Waits until `done` holds without polling the core, so nothing is drawn meanwhile.
inline bool wait_until(const std::function<bool()>& done, int ms = 10000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(caliper_test::scaled_wait(ms));
    while (std::chrono::steady_clock::now() < end) {
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return done();
}

// The producer pings the viewer and waits for the PONG, which the viewer's
// network thread sends only after it has handled every message the producer
// sent before the PING: then those snapshots sit in its slots and any ERROR
// it sent back has reached the producer.
inline bool viewer_caught_up(FakeProducer& p) {
    static uint32_t nonce = 7000;
    const uint32_t n = ++nonce;
    p.call([n](FakeProducer& f) {
        f.send(wire::Ping{n});
        return 0;
    });
    return wait_until([&] {
        return p.call([n](FakeProducer& f) { return std::count(f.pongs.begin(), f.pongs.end(), n) > 0; });
    });
}

// Polls and draws until `done` holds (the producer runs on its own thread).
inline bool poll_until(CaliperCore* core, const std::function<bool()>& done, int ms = 5000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(caliper_test::scaled_wait(ms));
    while (std::chrono::steady_clock::now() < end) {
        caliper_core_live_poll(core);
        caliper_core_frame(core);
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}

inline std::vector<float> ramp(int W, int H, float scale) {
    std::vector<float> v((size_t)W * H);
    for (int i = 0; i < W * H; ++i) v[(size_t)i] = scale * (float)i / (float)(W * H - 1);
    return v;
}

inline bool same_values(const std::vector<float>& got, const std::vector<float>& want) {
    if (got.size() != want.size()) return false;
    for (size_t i = 0; i < got.size(); ++i) {
        if (std::isnan(want[i]) ? !std::isnan(got[i]) : got[i] != want[i]) return false;
    }
    return true;
}

// An embed v1.2 view from the host's CPU memory. A stream cannot open a scene with its name.
inline void add_host_view(CaliperCore* core, const std::string& name) {
    std::vector<float> px(4 * 4, 0.5f);
    CaliperTensor t{};
    t.struct_size = sizeof t;
    t.data = px.data();
    t.dtype = CALIPER_DT_F32;
    t.ndim = 2;
    t.shape[0] = t.shape[1] = 4;
    t.strides[0] = 4;
    t.strides[1] = 1;
    t.device = CALIPER_DEV_CPU;
    CaliperViewDesc vd{};
    vd.struct_size = sizeof vd;
    vd.name = name.c_str();
    vd.tensor = &t;
    vd.vmax = 1.0f;
    REQUIRE_MESSAGE(caliper_core_view_tensor(core, &vd) == 1, caliper_core_last_error(core));
}

}  // namespace live_net_test
