// The views of the network stream. A fake producer sends a heatmap, an image, points, a series and a histogram to
// an offscreen embed core, and the probes and the readbacks of the core check what it drew: heatmap pixels against
// the CPU colormap reference, image bytes, points in their palette colors, and the values and steps of a series.
#include "../support/failing_metal_device.h"
#include "../support/gpu_skip.h"
#include "../support/live_net_core.h"
#include "../support/live_net_producer.h"

#include "compute/live/live_source.h"
#include "core/runner/probe_history_series.h"
#include "protocol/net/wire.h"
#include "runtime/embed/embed_core.h"
#include "runtime/embed/render_stats.h"
#include "runtime/live/live_attach.h"
#include "runtime/live/live_net_source.h"
#include "runtime/live/live_views_state.h"

#ifdef CALIPER_WITH_BUILDER
#include "runtime/catalog_providers/live_catalog.h"

#include <core/blueprint/format.h>
#include <core/session/history.h>
#endif

#include <caliper/embed.h>
#include <caliper/live.h>
#include <caliper/live_views.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace live_net_test;
namespace wire = caliper_net::wire;
using caliper_net::Json;

// A scene and a points view draw with the library pieces, which only a build with the builder part has.
#if defined(CALIPER_HAVE_DRAW)
TEST_CASE("live/net: a producer streams a heatmap, an image, points, a series and a histogram to "
          "an offscreen core attached by URL") {
    std::string no_gpu;
    CaliperCore* core = net_core(96, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer p;
    p.start();

    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    CHECK(caliper_core_live_attach_url(core, p.url().c_str()) == 0);   // already attached
    CaliperLiveStatus st = status(core);
    CHECK(st.attached == 1);
    CHECK(st.pending == 0);
    CHECK(st.client_alive == 1);
    CHECK(std::string(st.session) == "clp-test-4242");   // the session id, never the token
    CHECK(std::string(st.script) == "fake_train.py");
    CHECK(st.client_pid == 4242);
    CHECK(st.start_unix_ms == 1763200000000ull);
    // Every view of VIEWS is subscribed with its default data view.
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.sub_of.size(); }) == 5; }));
    CHECK(status(core).views == 5);

    // One snapshot of every kind.
    const int HW = 4, HH = 4 * 1;   // heat is 4 rows x 8 columns
    const std::vector<float> heat = ramp(8, HH, 1.0f);
    std::vector<uint8_t> img(4 * 4 * 4);
    for (size_t i = 0; i < img.size(); ++i) img[i] = (uint8_t)(i * 13 + 7);
    const int N = 6;
    std::vector<float> xy, labels;
    for (int i = 0; i < N; ++i) {
        xy.push_back((float)(i % 3));
        xy.push_back((float)(i / 3));
        labels.push_back((float)i);
    }
    const std::vector<float> bins = {1, 4, 9, 16, 25, 16, 9, 4};
    const std::vector<float> loss = {2.5f, 2.0f, 1.5f, 1.25f, 1.0f, 0.9f, 0.8f, 0.7f, 0.65f, 0.6f};
    (void)HW;
    p.call([&](FakeProducer& f) {
        f.heatmap(heat, HH, 8, CALIPER_NET_COLORMAP_MAGMA, 0.0, 1.0, CALIPER_NET_SNAP_RAW, {0.0, 1.0});
        wire::Snapshot i = f.snap("img", CALIPER_NET_KIND_IMAGE);
        i.data = wire::Section::make("data", CALIPER_NET_DTYPE_U8, {4, 4, 4}, img.data(), img.size());
        i.flags = CALIPER_NET_SNAP_RAW;
        f.send(i);
        wire::Snapshot pt = f.snap("pts", CALIPER_NET_KIND_POINTS);
        pt.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {N, 2}, xy.data(), xy.size() * 4);
        pt.aux = wire::Section::make("aux", CALIPER_NET_DTYPE_F32, {N}, labels.data(), labels.size() * 4);
        pt.points_dims = 2;
        pt.label_count = (uint64_t)N;
        pt.stats = {0, 5, 0, 2, 0, 1, 0, 0};
        f.send(pt);
        wire::Snapshot h = f.snap("hist", CALIPER_NET_KIND_HISTOGRAM);
        h.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {(int64_t)bins.size()}, bins.data(), bins.size() * 4);
        h.stats = {-2.0, 2.0};
        f.send(h);
        f.append(loss);
        return 0;
    });
    REQUIRE(poll_until(core, [&] {
        return caliper_core_live_view_count(core) == 5 && view_status(core, "heat").updates >= 1 &&
               view_status(core, "img").updates >= 1 && view_status(core, "pts").updates >= 1 &&
               view_status(core, "hist").updates >= 1 && view_status(core, "loss").updates >= 1;
    }));
    for (const char* n : {"heat", "img", "pts", "loss", "hist"}) {
        CAPTURE(std::string(n));
        CHECK(std::string(view_status(core, n).error).empty());
        CHECK(std::string(view_status(core, n).apply) == "live_views");
    }

    // Heatmap: byte-exact against the CPU colormap over the fixed range.
    CaliperLiveViewInfo vi = view_info(core, "heat");
    CHECK(vi.kind == CALIPER_LIVE_KIND_HEATMAP);
    CHECK(vi.width == 8);
    CHECK(vi.height == HH);
    CHECK(vi.imported == 1);   // read in place from the slot's MTLBuffer
    CHECK(readback(core, "heat", 8, HH) == map_ref(heat, 8, HH, CALIPER_NET_COLORMAP_MAGMA, 0.0f, 1.0f));
    // Image: the bytes as sent.
    CHECK(readback(core, "img", 4, 4) == img);
    // Copy counters (embed/render_stats.h): a network snapshot is copied once,
    // into its slot as it arrives, and the view then reads the slot in place.
    // A series and a histogram also copy their values at apply, as on every route.
    for (const auto& [n, bytes, per] : std::vector<std::tuple<const char*, uint64_t, uint64_t>>{
             {"heat", 8u * HH * 4u, 1}, {"img", 4u * 4u * 4u, 1}, {"pts", N * 12u + N * 4u, 1},
             {"hist", 2u * 8u * 4u, 2}, {"loss", 2u * 10u * 4u, 2}}) {
        CAPTURE(std::string(n));
        caliper_stats::ViewCopies vc{};
        REQUIRE(caliper_stats::view_copies(core, n, &vc));
        const uint64_t upd = view_status(core, n).updates;
        CHECK(upd == 1);
        CHECK(vc.total.copies == per * upd);
        CHECK(vc.total.bytes == bytes * upd);
    }
    // Points: (N, 2) arrived as the (N, 3) the view draws, in palette colours.
    CaliperLiveViewStatus ps = view_status(core, "pts");
    CHECK(ps.points_dims == 2);
    CHECK(ps.label_count == N);
    CHECK(ps.stats_count == 8);
    vi = view_info(core, "pts");
    CHECK(vi.count == N);
    CHECK(std::string(vi.path) == "points-imported");
    for (int i = 0; i < 3; ++i) caliper_core_frame(core);
    vi = view_info(core, "pts");
    REQUIRE(vi.width > 0);
    const std::vector<uint8_t> px = readback(core, "pts", vi.width, vi.height);
    std::set<uint32_t> seen;
    for (size_t i = 0; i + 4 <= px.size(); i += 4) {
        uint32_t c;
        std::memcpy(&c, &px[i], 4);
        seen.insert(c);
    }
    int hits = 0;
    for (int i = 0; i < N; ++i) hits += seen.count(caliper_live_views::kPalette[i]) ? 1 : 0;
    CHECK(hits == N);
    // Histogram and series: the values as sent.
    CHECK(values(core, "hist") == bins);
    CHECK(values(core, "loss") == loss);
    CHECK(view_status(core, "loss").series_total == loss.size());

    // Updates: an autoscaled heatmap replaces the first; the range is the stats.
    const std::vector<float> heat2 = ramp(8, HH, -3.0f);
    p.call([&](FakeProducer& f) {
        f.heatmap(heat2, HH, 8, CALIPER_NET_COLORMAP_RDBU, 0.0, 0.0,
                  CALIPER_NET_SNAP_RAW | CALIPER_NET_SNAP_AUTO_VMIN | CALIPER_NET_SNAP_AUTO_VMAX, {-3.0, 0.0});
        return 0;
    });
    // The second snapshot of the heatmap: each one is waited for before the next.
    REQUIRE(poll_until(core, [&] { return view_status(core, "heat").updates == 2; }));
    CHECK(readback(core, "heat", 8, HH) == map_ref(heat2, 8, HH, CALIPER_NET_COLORMAP_RDBU, -3.0f, 0.0f));
    CHECK(view_info(core, "heat").creates == 1);   // in place

    // Series deltas append; a message past the end leaves a gap of NaN.
    p.call([&](FakeProducer& f) {
        f.append({0.5f, 0.45f});
        f.send_series(15, {0.3f, 0.2f});   // indices 12..14 never arrive
        f.series.resize(17, 0.0f);
        return 0;
    });
    std::vector<float> want = loss;
    want.push_back(0.5f);
    want.push_back(0.45f);
    for (int i = 0; i < 3; ++i) want.push_back(NAN);
    want.push_back(0.3f);
    want.push_back(0.2f);
    REQUIRE(poll_until(core, [&] { return values(core, "loss").size() == want.size(); }));
    CHECK(same_values(values(core, "loss"), want));
    CHECK(view_status(core, "loss").series_total == 17);

    // Several snapshots between two polls: the newest wins and the skipped ones count.
    p.call([&](FakeProducer& f) {
        for (int k = 1; k <= 4; ++k)
            f.heatmap(std::vector<float>((size_t)8 * HH, 0.2f * (float)k), HH, 8, CALIPER_NET_COLORMAP_VIRIDIS, 0.0,
                      1.0, CALIPER_NET_SNAP_RAW);
        return 0;
    });
    REQUIRE(viewer_caught_up(p));   // all four are in the viewer's slots before the next poll
    REQUIRE(poll_until(core, [&] {
        return readback(core, "heat", 8, HH) ==
               map_ref(std::vector<float>((size_t)8 * HH, 0.8f), 8, HH, CALIPER_NET_COLORMAP_VIRIDIS, 0.0f, 1.0f);
    }));
    CHECK(view_status(core, "heat").skipped >= 1);
    st = status(core);
    CHECK(st.client_alive == 1);
    CHECK(st.errors == 0);
    CHECK(p.call([](FakeProducer& f) { return f.errors.size(); }) == 0);   // the viewer had no complaint

    // The producer ends: the views keep their last pixels. The viewer connects again after its first
    // wait, and the fake producer still listens. It then lists the session as ended, thus the end is
    // a lasting state and not one that a slow frame can miss.
    p.call([](FakeProducer& f) {
        f.exited = true;
        f.send(wire::Bye{CALIPER_NET_BYE_SHUTDOWN, "the producer is exiting"});
        f.close(CALIPER_NET_CLOSE_GOING_AWAY);
        return 0;
    });
    REQUIRE(poll_until(core, [&] { return status(core).client_alive == 0; }));
    CHECK(status(core).views == 5);
    CHECK(caliper_core_live_view_count(core) == 5);
    CHECK(readback(core, "heat", 8, HH) ==
          map_ref(std::vector<float>((size_t)8 * HH, 0.8f), 8, HH, CALIPER_NET_COLORMAP_VIRIDIS, 0.0f, 1.0f));
    CHECK(same_values(values(core, "loss"), want));

    caliper_core_live_detach(core);
    CHECK(caliper_core_live_poll(core) == -1);
    guard.close();
}
#endif  // CALIPER_HAVE_DRAW

// The receiver thread fills a slot that no frame holds while the frame thread reads the slot it
// claimed. Here the producer sends each snapshot directly before a frame, thus both threads work on
// the slots of one view at the same time. Under ThreadSanitizer this case checks that access
// pattern: the receiver writes the payload and the statistics, and the frame reads both. The
// second half of the snapshots is larger than one slot grain (NetSource::kSlotGrain). Thus the
// slots get new buffers while frames run.
TEST_CASE("live/net: frames read complete histograms while the receiver fills the other slots") {
    std::string no_gpu;
    CaliperCore* core = net_core(96, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer p;
    p.start();
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.sub_of.size(); }) == 5; }));

    // Each size has more snapshots than a view has slots. Snapshot k holds k in every bin, and its
    // statistics give the range [k, k + 1]. The small size is that of the histogram in the case above.
    const int per_size = (int)caliper_live::NetSource::kSlots + 1;
    const size_t small_bins = 8;
    const size_t large_bins = caliper_live::NetSource::kSlotGrain / sizeof(float) + small_bins;   // past one grain
    const int last = 2 * per_size;
    // Every frame shows one whole snapshot with its own range, and never an older one than the frame before.
    float shown = 0.0f;
    bool whole = true, ranged = true, in_order = true, sized = true;
    const auto look = [&] {
        const caliper_live_views::View* view = caliper_live_views::find(core, "hist");
        if (!view) return;   // no snapshot applied yet
        const std::vector<float> v = values(core, "hist");
        if (v.empty()) return;
        whole = whole && std::all_of(v.begin(), v.end(), [&](float x) { return x == v[0]; });
        ranged = ranged && view->numeric.low() == v[0] && view->numeric.high() == v[0] + 1.0f;
        in_order = in_order && v[0] >= shown;
        sized = sized && v.size() == (v[0] <= (float)per_size ? small_bins : large_bins);
        shown = v[0];
    };
    // The producer sends one snapshot, and the frame thread polls and draws at once. Thus the
    // receiver fills a slot for snapshot k while the frame takes snapshot k or an earlier one.
    for (int k = 1; k <= last; ++k) {
        p.call([&](FakeProducer& f) {
            const std::vector<float> bins(k <= per_size ? small_bins : large_bins, (float)k);
            wire::Snapshot h = f.snap("hist", CALIPER_NET_KIND_HISTOGRAM);
            h.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {(int64_t)bins.size()}, bins.data(),
                                         bins.size() * 4);
            h.stats = {(double)k, (double)k + 1.0};
            f.send(h);
            return 0;
        });
        caliper_core_live_poll(core);
        caliper_core_frame(core);
        look();
    }
    REQUIRE(poll_until(core, [&] {
        look();
        return shown == (float)last;
    }));
    CHECK(whole);
    CHECK(ranged);
    CHECK(in_order);
    CHECK(sized);
    CHECK(std::string(view_status(core, "hist").error).empty());
    CHECK(status(core).errors == 0);
    CHECK(p.call([](FakeProducer& f) { return f.errors.size(); }) == 0);

    caliper_core_live_detach(core);
    guard.close();
}

// A heatmap view keeps a pointer into the slot it shows, and the hover tooltip reads the values
// there. The source must thus keep that slot claimed until the view adopts another snapshot. A
// paused display and a failed apply adopt none.
TEST_CASE("live/net: a heatmap that adopts no new snapshot keeps the values of the one it shows") {
    std::string no_gpu;
    CaliperCore* core = net_core(96, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer p;
    p.start();
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.sub_of.size(); }) == 5; }));

    const int W = 8, H = 4;
    const std::vector<float> first = ramp(W, H, 1.0f);
    p.call([&](FakeProducer& f) {
        f.heatmap(first, H, W, CALIPER_NET_COLORMAP_MAGMA, 0.0, 1.0, CALIPER_NET_SNAP_RAW, {0.0, 1.0});
        return 0;
    });
    REQUIRE(poll_until(core, [&] { return view_info(core, "heat").updates == 1; }));
    // The values that the view shows, as the hover tooltip reads them.
    const auto shown_values = [&] {
        const caliper_live_views::View* view = caliper_live_views::find(core, "heat");
        const auto* texture = caliper_live_views::find_v12(core, "heat");
        const uint8_t* pixels = view && texture ? view->texture.pixels(*texture) : nullptr;
        std::vector<float> v;
        if (pixels) {
            v.resize(first.size());
            std::memcpy(v.data(), pixels, v.size() * sizeof(float));
        }
        return v;
    };
    REQUIRE(shown_values() == first);

    // More snapshots than a view has slots. Without the claim, the network thread takes the shown slot
    // for one of them (it takes the lowest free slot, thus for the second one).
    const uint64_t later = caliper_live::NetSource::kSlots + 1;
    const auto send_flat = [&](uint64_t k, uint64_t flags) {
        p.call([&](FakeProducer& f) {
            f.heatmap(std::vector<float>((size_t)W * H, (float)k / (float)(later + 1)), H, W,
                      CALIPER_NET_COLORMAP_MAGMA, 0.0, 1.0, flags);
            return 0;
        });
        REQUIRE(viewer_caught_up(p));   // the snapshot is in a slot of the viewer
    };

    SUBCASE("while the display is paused") {
        caliper_core_live_set_paused(core, 1);
        for (uint64_t k = 1; k <= later; ++k) {
            send_flat(k, CALIPER_NET_SNAP_RAW);
            REQUIRE(poll_until(core, [&] { return view_info(core, "heat").dropped == k; }));
            CHECK(shown_values() == first);
        }
        CHECK(view_info(core, "heat").updates == 1);
    }
    SUBCASE("after applies that fail") {
        // An automatic lower bound needs the statistics, and these snapshots carry none.
        for (uint64_t k = 1; k <= later; ++k) {
            send_flat(k, CALIPER_NET_SNAP_RAW | CALIPER_NET_SNAP_AUTO_VMIN);
            REQUIRE(poll_until(core, [&] { return status(core).errors == k; }));
            CHECK(shown_values() == first);
        }
        CHECK(view_info(core, "heat").updates == 1);
    }
    CHECK(readback(core, "heat", W, H) == map_ref(first, W, H, CALIPER_NET_COLORMAP_MAGMA, 0.0f, 1.0f));

    caliper_core_live_detach(core);
    guard.close();
}

TEST_CASE("live/net: a snapshot's step stamp reaches the view info when VIEWS listed timelines, step first") {
    std::string no_gpu;
    CaliperCore* core = net_core(96, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer p;
    p.list_timelines();
    p.start();
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    {
        const std::vector<std::string> caps = p.call([](FakeProducer& f) { return f.hello_caps; });
        CHECK(std::find(caps.begin(), caps.end(), std::string(CALIPER_NET_CAP_TIMELINES)) != caps.end());
    }
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.sub_of.size(); }) == 5; }));

    const std::vector<float> heat = ramp(8, 4, 1.0f);
    auto send_heat = [&](bool stamped, int64_t step_value) {
        p.call([&](FakeProducer& f) {
            wire::Snapshot s = f.snap("heat", CALIPER_NET_KIND_HEATMAP);
            s.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {4, 8}, heat.data(), heat.size() * 4);
            s.flags = CALIPER_NET_SNAP_RAW;
            s.stats = {0.0, 1.0};
            const int64_t stamp[2] = {step_value, 123456};
            if (stamped) s.stamp = wire::Section::make("stamp", CALIPER_NET_DTYPE_I64, {2}, stamp, sizeof stamp);
            f.send(s);
            return 0;
        });
    };
    // Each wait counts the snapshots sent so far, and each one is waited for before the next.
    send_heat(false, 0);
    REQUIRE(poll_until(core, [&] { return view_status(core, "heat").updates == 1; }));
    CHECK(view_info(core, "heat").step == INT64_MIN);
    send_heat(true, 42);
    REQUIRE(poll_until(core, [&] { return view_status(core, "heat").updates == 2; }));
    CHECK(view_info(core, "heat").step == 42);
    send_heat(true, CALIPER_NET_STAMP_ABSENT);   // absent on the step timeline
    REQUIRE(poll_until(core, [&] { return view_status(core, "heat").updates == 3; }));
    CHECK(view_info(core, "heat").step == INT64_MIN);
    send_heat(true, 43);
    REQUIRE(poll_until(core, [&] { return view_status(core, "heat").updates == 4; }));
    CHECK(view_info(core, "heat").step == 43);
    send_heat(false, 0);
    REQUIRE(poll_until(core, [&] { return view_status(core, "heat").updates == 5; }));
    CHECK(view_info(core, "heat").step == INT64_MIN);
    caliper_core_live_detach(core);
    guard.close();
}

TEST_CASE("live/net: only the selected probe history offer is hidden from Live views") {
    std::string no_gpu;
    CaliperCore* core = net_core(96, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    auto retention = std::make_shared<caliper_live::Retention>();
    const std::string prefix = "probe.class_separation.logits_history.";
    const std::string probe = prefix + "128.0";
    std::vector<float> retained;
    std::vector<int64_t> retained_steps;
    std::string announced_session;
    std::optional<std::size_t> announced_rows;
    std::map<std::string, std::uint64_t> announced_series;
    std::optional<std::uint64_t> retained_id;
    CoreGuard guard(core);
    retention->session = [&](const std::string& session, std::optional<std::size_t> rows,
                             const std::map<std::string, std::uint64_t>& series_ids) {
        announced_session = session;
        announced_rows = rows;
        announced_series = series_ids;
    };
    retention->series = [&](const std::string&, const std::string& name, uint64_t view_id, uint64_t, uint64_t,
                            const std::vector<float>& values, const std::vector<int64_t>& steps) {
        if (name != probe) return;
        retained = values;
        retained_steps = steps;
        retained_id = view_id;
    };
    core->live_retention = retention;
    FakeProducer p;
    const auto add_series = [&](const std::string& name) {
        Json entry = p.views.at(3);
        entry.set("id", p.views.size() + 1);
        entry.set("name", name);
        p.views.push(std::move(entry));
    };
    add_series(probe);
    std::vector<std::string> ordinary{prefix + "summary", prefix + "512.0"};
    bool complete = true;
    bool step_listed = true;
    bool other_offer = false;
    bool changing = false;
    SUBCASE("a complete group changes within the session") { changing = true; }
    SUBCASE("the last complete group is selected") { other_offer = true; }
    SUBCASE("the last column has a different row count") { complete = false; }
    SUBCASE("a complete group has no step timeline") { step_listed = false; }
    const bool recognized = complete && step_listed;
    if (other_offer)
        for (std::size_t col = 0; col < caliper_live::kProbeClasses; ++col)
            ordinary.push_back(prefix + "64." + std::to_string(col));
    for (const auto& name : ordinary) add_series(name);
    std::vector<std::string> probe_columns{probe};
    for (std::size_t col = 1; col < caliper_live::kProbeClasses; ++col) {
        const bool other_rows = !complete && col + 1 == caliper_live::kProbeClasses;
        probe_columns.push_back(prefix + (other_rows ? "64." : "128.") + std::to_string(col));
        add_series(probe_columns.back());
    }
    if (step_listed) p.list_timelines();
    const auto view_count = p.views.size();
    p.minor = CALIPER_NET_MINOR_3_2;
    p.welcome_caps = {CALIPER_NET_CAP_TIMELINES};
    p.start();
    REQUIRE(caliper_core_live_attach_url(core, p.url().c_str()) == 1);
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.sub_of.size(); }) == view_count; }));
    {
        std::lock_guard<std::mutex> lock(retention->mutex);
        CHECK(announced_session == p.id.id);
        REQUIRE(announced_series.count(probe) == 1);
        CHECK(announced_series.at(probe) == 6);
        if (recognized) CHECK(announced_rows == 128);
        else CHECK_FALSE(announced_rows);
        CHECK(announced_series.size() == 1 + ordinary.size() + probe_columns.size());
    }
    const auto hidden_count = recognized ? caliper_live::kProbeClasses : 0;
    REQUIRE(poll_until(core, [&] { return status(core).views == static_cast<int>(view_count - hidden_count); }));
    CHECK(std::string(view_status(core, "loss").name) == "loss");
    for (const auto& name : ordinary) CHECK(std::string(view_status(core, name).name) == name);
    for (const auto& name : probe_columns)
        CHECK(std::string(view_status(core, name).name) == (recognized ? "" : name));
    p.call([&](FakeProducer& f) {
        const float value = 3.5f;
        const int64_t stamps[2] = {7, 1000};
        wire::Series s;
        s.sub = f.sub_of.at(probe);
        s.view = probe;
        s.total = 1;
        s.stamp_ns = 1000;
        s.values = wire::Section::make("values", CALIPER_NET_DTYPE_F32, {1}, &value, sizeof value);
        if (step_listed)
            s.stamps = wire::Section::make("stamps", CALIPER_NET_DTYPE_I64, {1, 2}, stamps, sizeof stamps);
        f.send(s);
        return 0;
    });
    if (!recognized) REQUIRE(poll_until(core, [&] { return view_status(core, probe).updates == 1; }));
    if (recognized) {
        REQUIRE(wait_until([&] {
            std::lock_guard<std::mutex> lock(retention->mutex);
            return !retained.empty();
        }));
        std::lock_guard<std::mutex> lock(retention->mutex);
        CHECK(retained == std::vector<float>{3.5f});
        CHECK(retained_steps == std::vector<int64_t>{7});
        CHECK(retained_id == 6);
    }
    if (changing) {
        const auto previous_subs = p.call([](FakeProducer& f) { return f.sub_of; });
        p.call([&](FakeProducer& f) {
            Json next = Json::array();
            for (auto entry : f.views.items()) {
                if (entry.find("name")->as_string() == probe) entry.set("id", view_count + 1);
                next.push(std::move(entry));
            }
            f.replace_views(std::move(next));
        });
        REQUIRE(poll_until(core, [&] {
            return p.call([&](FakeProducer& f) {
                return std::all_of(probe_columns.begin(), probe_columns.end(),
                                   [&](const auto& col) { return f.subscribes.at(col) == 2; });
            });
        }));
        {
            std::lock_guard<std::mutex> lock(retention->mutex);
            CHECK(announced_rows == 128);
            CHECK(announced_series.at(probe) == view_count + 1);
        }
        p.call([&](FakeProducer& f) {
            for (const auto& col : probe_columns) {
                CHECK(f.sub_of.at(col) != previous_subs.at(col));
                if (col != probe)
                    CHECK(std::count(f.unsubscribed.begin(), f.unsubscribed.end(), previous_subs.at(col)) == 1);
            }
            CHECK(f.sub_of.at("loss") == previous_subs.at("loss"));
            Json next = Json::array();
            for (const auto& entry : f.views.items())
                if (entry.find("name")->as_string() != probe) next.push(entry);
            f.replace_views(std::move(next));
        });
        REQUIRE(poll_until(core, [&] {
            return status(core).views == static_cast<int>(view_count - 1) &&
                   p.call([&](FakeProducer& f) {
                       return f.subscribes.at(probe_columns.back()) == 3;
                   });
        }));
        CHECK(std::string(view_status(core, probe_columns.back()).name) == probe_columns.back());
        std::lock_guard<std::mutex> lock(retention->mutex);
        CHECK_FALSE(announced_rows);
        CHECK(announced_series.count(probe) == 0);
    }
    caliper_core_live_detach(core);
    guard.close();
}

TEST_CASE("live/net: stamped arrivals reach retention before a frame consumes them") {
    std::string no_gpu;
    CaliperCore* core = net_core(96, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    std::vector<std::pair<int64_t, float>> snapshots, resources;
    auto retention = std::make_shared<caliper_live::Retention>();
    CoreGuard guard(core);
    retention->snapshot = [&](const std::string& name, const caliper_live::Snapshot& snapshot) {
        if (name == "heat") snapshots.emplace_back(snapshot.step, *static_cast<float*>(snapshot.host_base));
    };
    retention->resource = [&](const caliper_live::ReceivedResource& resource) {
        float value = 0;
        std::memcpy(&value, resource.bytes->data(), sizeof value);
        resources.emplace_back(resource.step, value);
    };
    core->live_retention = retention;
    FakeProducer p;
    p.list_timelines();
    p.welcome_caps = {CALIPER_NET_CAP_RESOURCES, CALIPER_NET_CAP_TIMELINES};
    p.start();
    REQUIRE(caliper_core_live_attach_url(core, p.url().c_str()) == 1);
    REQUIRE(wait_until([&] { return p.call([](FakeProducer& f) { return f.sub_of.size(); }) == 5; }));
    // Deliver several evaluations without a poll, a take, or a rendered frame.
    p.call([](FakeProducer& f) {
        for (int64_t step = 1; step <= 8; ++step) {
            const float value = float(step);
            wire::Snapshot snapshot = f.snap("heat", CALIPER_NET_KIND_HEATMAP);
            snapshot.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {1, 1}, &value, sizeof value);
            const int64_t stamp[] = {step, 123456};
            snapshot.stamp = wire::Section::make("stamp", CALIPER_NET_DTYPE_I64, {2}, stamp, sizeof stamp);
            snapshot.flags = CALIPER_NET_SNAP_RAW;
            snapshot.stats = {0.0, 8.0};
            f.send(snapshot);
            wire::Resource resource;
            resource.program = "capture";
            resource.resource = "values";
            resource.step = step;
            resource.count = 1;
            resource.stride = 4;
            resource.data = wire::Section::make("data", CALIPER_NET_DTYPE_U8, {4}, &value, sizeof value);
            f.send(resource);
        }
        return 0;
    });
    REQUIRE(wait_until([&] {
        std::lock_guard<std::mutex> lock(retention->mutex);
        return snapshots.size() == 8 && resources.size() == 8;
    }));
    {
        std::lock_guard<std::mutex> lock(retention->mutex);
        for (int step = 1; step <= 8; ++step) {
            CHECK(snapshots[step - 1].first == step);
            CHECK(snapshots[step - 1].second == float(step));
            CHECK(resources[step - 1] == snapshots[step - 1]);
        }
    }
    CHECK(caliper_live_stream(core)->take_resources().empty());
    caliper_core_live_detach(core);
    retention->close();
    guard.close();
}

#ifdef CALIPER_WITH_BUILDER
// A frame can still hold the histogram of step 100 after the network thread received the one of step 140. The older
// step is a late arrival and no restart of the run, thus each source keeps its later steps.
TEST_CASE("live/net: a histogram that arrives while a frame holds an older one keeps the steps of a series") {
    std::string no_gpu;
    CaliperCore* core = net_core(96, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};

    caliper_builder::StepHistory history;
    const auto parsed = caliper_builder::blueprint::parse_toml(
        "caliper_blueprint = 4\n[[source]]\nid = 'loss'\ncatalog = 'live:loss'\nhistory = 1024\n");
    REQUIRE(parsed.ok());
    history.configure(parsed.blueprint);
    caliper_host::LiveCatalog::Options options;
    options.history = &history;
    caliper_host::LiveCatalog catalog(options);
    const auto kept = [&](const std::string& source) {
        std::string steps;
        for (const auto& [step, value] : history.window(source, 0, 1000)) steps += std::to_string(step) + " ";
        return steps;
    };
    FakeProducer p;
    p.list_timelines();
    p.start();
    // The connection of the app. Before the producer names its session, the run has the address alone as its name.
    const std::string address = caliper_live::stream_run(p.url(), {});
    auto retention = std::make_shared<caliper_live::Retention>();
    catalog.connect(*retention, address, p.url());
    REQUIRE(history.run() == address);
    std::promise<void> views;
    retention->session = [&, connected = retention->session](const auto& session, auto rows, const auto& series) {
        connected(session, rows, series);
        views.set_value();
    };
    core->live_retention = retention;
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    views.get_future().get();
    REQUIRE(p.fence(1));  // The subscriptions precede the PONG.

    const auto send_loss = [&](const std::vector<int64_t>& steps) {
        p.call([&](FakeProducer& f) { f.append(std::vector<float>(steps.begin(), steps.end()), steps); });
    };
    const auto send_histogram = [&](int64_t at) {
        p.call([&](FakeProducer& f) {
            const std::vector<float> bins(8, float(at));
            const int64_t stamp[] = {at, 123456};
            wire::Snapshot h = f.snap("hist", CALIPER_NET_KIND_HISTOGRAM);
            h.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {8}, bins.data(), bins.size() * 4);
            h.stats = {0.0, 1.0};
            h.stamp = wire::Section::make("stamp", CALIPER_NET_DTYPE_I64, {2}, stamp, sizeof stamp);
            f.send(h);
        });
    };

    // The PONG follows each message that the network thread handled. The frame takes the histogram of step 100 and the
    // series through step 130.
    send_loss({90, 100, 110, 120, 130});
    send_histogram(100);
    REQUIRE(p.fence(1));
    caliper_core_live_poll(core);
    // The network thread receives the histogram of step 140 before that frame reaches the catalog.
    send_histogram(140);
    REQUIRE(p.fence(1));
    REQUIRE(kept("live:hist") == "100 140 ");
    const uint64_t epoch = history.epoch();
    catalog.update(core, "clp-test-4242");
    REQUIRE(catalog.step("live:hist") == 100);   // the frame held the older one
    send_loss({140, 150});
    REQUIRE(p.fence(1));
    caliper_core_live_poll(core);
    catalog.update(core, "clp-test-4242");

    CHECK(history.epoch() == epoch);   // no restart of the run
    CHECK(kept("loss") == "90 100 110 120 130 140 150 ");
    CHECK(kept("live:hist") == "100 140 ");
    caliper_core_live_detach(core);
    retention->close();
    guard.close();

    // The session came before the first data, thus no step is kept under the address alone.
    REQUIRE(history.run() != address);
    history.select_run(address);
    CHECK(kept("loss").empty());
    CHECK(kept("live:hist").empty());
}
#endif  // CALIPER_WITH_BUILDER

TEST_CASE("live/net: a slot allocation loss preserves the last snapshot and the subscription") {
    FailSecondMetalAllocation device;
    if (!device.has_gpu()) CALIPER_SKIP_NO_GPU("no Metal device for the receiver's snapshot slots");
    REQUIRE(device.get());
    FakeProducer producer;
    producer.start();
    std::string error;
    auto source = caliper_live::open_net_source(producer.url(), device.get(), &error);
    INFO(error);
    REQUIRE(source);
    REQUIRE(wait_until([&] { return producer.call([](FakeProducer& f) { return f.sub_of.count("heat"); }); }));

    std::vector<caliper_live::SourceView> views;
    REQUIRE(source->sync(&views));
    const auto heat = std::find_if(views.begin(), views.end(), [](const auto& v) { return v.name == "heat"; });
    const auto image = std::find_if(views.begin(), views.end(), [](const auto& v) { return v.name == "img"; });
    REQUIRE(heat != views.end());
    REQUIRE(image != views.end());
    const auto send_heat = [&](float value) {
        return producer.call([value](FakeProducer& f) {
            f.heatmap({value}, 1, 1, 0, 0, 1, CALIPER_NET_SNAP_RAW);
            return caliper_live::SnapshotLoss{f.sub_of.at("heat"), f.seq};
        });
    };

    const auto first = send_heat(1.0f);
    REQUIRE(viewer_caught_up(producer));
    caliper_live::Snapshot good;
    REQUIRE(source->take(heat->key, 0, &good));
    CHECK(*static_cast<float*>(good.host_base) == 1.0f);
    CHECK_FALSE(source->last_snapshot_loss(heat->key).has_value());

    const auto failed = send_heat(2.0f);
    REQUIRE(viewer_caught_up(producer));
    const auto loss = source->last_snapshot_loss(heat->key);
    REQUIRE(loss.has_value());
    CHECK(loss->sub == failed.sub);
    CHECK(loss->seq == failed.seq);
    CHECK_FALSE(source->last_snapshot_loss(image->key).has_value());
    std::vector<caliper_live::SourceView> changed;
    const auto& offered = source->sync(&changed) ? changed : views;
    REQUIRE(std::any_of(offered.begin(), offered.end(), [&](const auto& v) {
        return v.name == heat->name && v.key == heat->key && v.kind == heat->kind;
    }));
    CHECK(source->data_view_of(heat->key, nullptr, nullptr));
    caliper_live::Snapshot next;
    CHECK_FALSE(source->take(heat->key, good.seq, &next));
    CHECK(*static_cast<float*>(good.host_base) == 1.0f);

    // Drop the original claim before reading the published snapshot again.
    source->unclaim(heat->key);
    caliper_live::Snapshot published;
    REQUIRE(source->take(heat->key, 0, &published));
    CHECK(published.seq == good.seq);
    CHECK(published.slot == good.slot);
    CHECK(*static_cast<float*>(published.host_base) == 1.0f);

    const auto recovered = send_heat(3.0f);
    REQUIRE(viewer_caught_up(producer));
    CHECK(recovered.sub == first.sub);
    CHECK(failed.sub == first.sub);
    REQUIRE(source->take(heat->key, good.seq, &next));
    CHECK(next.seq == good.seq + 1);
    CHECK(*static_cast<float*>(next.host_base) == 3.0f);
}

TEST_CASE("live/net: a snapshot's cadence (protocol 3.2 draft) reaches the source's view cadences") {
    std::string no_gpu;
    CaliperCore* core = net_core(96, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer p;
    p.minor = CALIPER_NET_MINOR_3_2;
    p.start();
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.sub_of.size(); }) == 5; }));
    caliper_live::Source* src = caliper_live_stream(core);
    REQUIRE(src != nullptr);
    const std::vector<float> heat = ramp(8, 4, 1.0f);
    auto send_heat = [&](bool with_cadence) {
        p.call([&](FakeProducer& f) {
            wire::Snapshot s = f.snap("heat", CALIPER_NET_KIND_HEATMAP);
            s.data = wire::Section::make("data", CALIPER_NET_DTYPE_F32, {4, 8}, heat.data(), heat.size() * 4);
            s.flags = CALIPER_NET_SNAP_RAW;
            s.stats = {0.0, 1.0};
            if (with_cadence) {
                Json c = Json::object();
                c.set("every", 59);
                c.set("limit", "budget");
                s.cadence = c;
            }
            f.send(s);
            return 0;
        });
    };
    // Each wait counts the snapshots sent so far, and each one is waited for before the next.
    send_heat(false);
    REQUIRE(poll_until(core, [&] { return view_status(core, "heat").updates == 1; }));
    CHECK(src->view_cadences().count("heat") == 0);
    send_heat(true);
    REQUIRE(poll_until(core, [&] { return view_status(core, "heat").updates == 2; }));
    const auto cadences = src->view_cadences();
    REQUIRE(cadences.count("heat") == 1);
    Json c;
    REQUIRE(Json::parse(cadences.at("heat").data(), cadences.at("heat").size(), &c, nullptr));
    CHECK(c.find("limit")->as_string() == "budget");
    caliper_core_live_detach(core);
    guard.close();
}

// A data view request goes out on the view's own subscription from the frame
// thread without waiting, and the producer's resolved form is kept with the
// view's offer from VIEWS (what a data view picker reads).
TEST_CASE("live/net: request_data_view sends VIEW_REQUEST on the view's subscription; the resolved form is kept") {
    std::string no_gpu;
    CaliperCore* core = net_core(64, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer p;
    p.start();
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.sub_of.size(); }) == 5; }));
    caliper_live::Source* src = caliper_live_stream(core);
    REQUIRE(src != nullptr);
    const uint64_t key = caliper_live_view_key(core, "heat");
    REQUIRE(key != 0);
    CHECK(caliper_live_view_key(core, "nope") == 0);
    std::string err;
    CHECK_FALSE(src->request_data_view(key, "[1]", &err));
    CHECK(err.find("JSON object") != std::string::npos);
    CHECK_FALSE(src->request_data_view(key + 999, "{}", &err));
    REQUIRE(src->request_data_view(key, R"({"index":{"rows":[0,2]}})", &err));
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.view_requests.size(); }) == 1; }));
    const auto vr = p.call([](FakeProducer& f) { return f.view_requests[0]; });
    CHECK(vr.view == "heat");
    CHECK(vr.sub == p.call([](FakeProducer& f) { return f.sub_of.at("heat"); }));
    CHECK(vr.data_view.find("index")->find("rows")->size() == 2);
    Json resolved, offer;
    REQUIRE(poll_until(core, [&] {
        return src->data_view_of(key, &resolved, &offer) && resolved.is_object() && resolved.has("index");
    }));
    CHECK(resolved.find("source")->as_string() == "src");
    CHECK(offer.find("name")->as_string() == "heat");
    CHECK(offer.find("sources")->at(0).find("dims")->size() == 2);
    guard.close();
}

TEST_CASE("live/net: stamped series deltas fill per-value steps and view step while unstamped series do not") {
    std::string no_gpu;
    CaliperCore* core = net_core(96, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    std::unique_ptr<CaliperCore, decltype(&caliper_core_shutdown)> cleanup(core, &caliper_core_shutdown);

    {
        FakeProducer plain;
        plain.start();
        REQUIRE(caliper_core_live_attach_url(core, plain.url().c_str()) == 1);
        REQUIRE(poll_until(core, [&] { return plain.call([](FakeProducer& f) { return f.sub_of.count("loss"); }) == 1; }));
        plain.call([](FakeProducer& f) {
            f.append({1.0f, 2.0f, 3.0f});
            return 0;
        });
        REQUIRE(poll_until(core, [&] { return values(core, "loss").size() == 3; }));
        std::vector<int64_t> steps;
        REQUIRE(caliper_live_stream(core) != nullptr);
        CHECK_FALSE(caliper_live_stream(core)->series_steps("loss", 0, 3, &steps));
        CHECK(view_info(core, "loss").step == INT64_MIN);
        caliper_core_live_detach(core);
    }

    FakeProducer p;
    p.list_timelines();
    p.welcome_caps = {CALIPER_NET_CAP_TIMELINES};
    p.start();
    REQUIRE(caliper_core_live_attach_url(core, p.url().c_str()) == 1);
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.sub_of.count("loss"); }) == 1; }));

    p.call([](FakeProducer& f) {
        auto send_delta = [&](uint64_t start, uint64_t total, const std::vector<float>& vals,
                              const std::vector<int64_t>& stamps) {
            wire::Series s;
            s.sub = f.sub_of.at("loss");
            s.view = "loss";
            s.start = start;
            s.total = total;
            s.stamp_ns = 1000;
            s.values = wire::Section::make("values", CALIPER_NET_DTYPE_F32, {(int64_t)vals.size()},
                                           vals.data(), vals.size() * sizeof(float));
            s.stamps = wire::Section::make("stamps", CALIPER_NET_DTYPE_I64, {(int64_t)vals.size(), 2},
                                           stamps.data(), stamps.size() * sizeof(int64_t));
            f.send(s);
        };
        send_delta(0, 3, {10.0f, 20.0f, 30.0f}, {0, 100, 1, 200, 4, 400});
        send_delta(2, 4, {35.0f, 40.0f}, {5, 500, 8, 800});
        send_delta(6, 8, {70.0f, 80.0f}, {CALIPER_NET_STAMP_ABSENT, 900, 12, 1200});
        return 0;
    });
    REQUIRE(poll_until(core, [&] { return values(core, "loss").size() == 8; }));

    std::vector<int64_t> steps;
    REQUIRE(caliper_live_stream(core) != nullptr);
    REQUIRE(caliper_live_stream(core)->series_steps("loss", 0, 8, &steps));
    CHECK(steps == std::vector<int64_t>{0, 1, 5, 8, INT64_MIN, INT64_MIN, INT64_MIN, 12});
    CHECK(view_info(core, "loss").step == 12);
}
