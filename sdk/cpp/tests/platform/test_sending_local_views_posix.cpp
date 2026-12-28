// A local reader checks tensor shapes and values in shared memory.
#include <caliper/caliper.hpp>
#include <caliper/live.h>
#include "caliper/live_net.h"
#include "protocol/net/wire.h"
#include "sending_support.h"
#include "support/live_viewer.h"
#include "test_viewer_helper.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>
#include <unistd.h>

TEST_CASE("open_local streams heatmaps, strided/typed views, images, points, series, and histograms via shm") {
    const fs::path scratch_dir = fs::path(CALIPER_CPP_TEST_SCRATCH_DIR) / "local_shm_test";
    std::error_code ec;
    fs::remove_all(scratch_dir, ec);
    fs::create_directories(scratch_dir, ec);

    Run sess;
    caliper::LocalOptions lo;
    lo.session = "cpp-test-" + std::to_string(getpid());
    lo.script = "local_shm_test";
    lo.data_dir = scratch_dir.string();
    lo.write_session_file = true;
    sess.open_local(lo);
    REQUIRE(sess.local_open());
    CHECK(sess.local_session() == lo.session);
    CHECK_FALSE(sess.local_attached());
    Run other;
    CHECK_THROWS_AS(other.open_local(lo), std::runtime_error);
    REQUIRE(fs::exists(sess.local_session_file()));

    // 1. Strided f32 heatmap (transposed 2x3 from 3x2 backing array)
    std::vector<float> backing = {1.0f, 4.0f, 2.0f, 5.0f, 3.0f, 6.0f};
    auto strided = caliper::TensorView::from_cpu(backing.data(), caliper::DType::F32, {2, 3}, {1, 2});
    caliper::ShowOptions show_magma;
    show_magma.cmap = "magma";
    show_magma.rate_hz = 0.0;
    REQUIRE(sess.show(strided, "strided_hm", show_magma));

    // A generic CUDA pointer carries no stream contract. Only its explicit
    // CPU callback can supply bytes, even on a host with ATS support.
    int stages = 0;
    caliper::TensorView generic;
    generic.device = caliper::Device::cuda();
    generic.shape = strided.shape;
    generic.to_cpu = [&] {
        ++stages;
        return strided;
    };
    REQUIRE(sess.show(generic, "generic", show_magma));
    CHECK(stages == 1);

    // 2. f16 heatmap (IEEE 754 half: 1.0 = 0x3C00, 2.0 = 0x4000, -1.0 = 0xBC00, 0.5 = 0x3800)
    std::vector<uint16_t> f16_data = {0x3C00, 0x4000, 0xBC00, 0x3800};
    auto f16_tv = caliper::TensorView::from_cpu(f16_data.data(), caliper::DType::F16, {2, 2});
    caliper::ShowOptions show_now;
    show_now.rate_hz = 0.0;
    REQUIRE(sess.show(f16_tv, "half_hm", show_now));

    // 3. RGB u8 image (2x2x3 -> promoted to RGBA u8)
    std::vector<uint8_t> rgb = {255, 0, 0, 0, 255, 0, 0, 0, 255, 128, 128, 128};
    REQUIRE(sess.show(caliper::TensorView::from_vector(rgb, {2, 2, 3}), "img", show_now));

    // 4. 2D points with scalar aux
    std::vector<float> xy = {0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f};
    std::vector<float> aux = {0.25f, 0.5f, 0.75f};
    caliper::PointsOptions pts_now;
    pts_now.rate_hz = 0.0;
    REQUIRE(sess.points(caliper::TensorView::from_vector(xy, {3, 2}),
                        caliper::TensorView::from_vector(aux, {3}), "pts", pts_now));

    // 5. Series ring buffer
    REQUIRE(sess.series(1.5, "loss"));
    REQUIRE(sess.series(0.75, "loss"));
    REQUIRE(sess.series(0.25, "loss"));

    // 6. Histogram
    std::vector<float> vals = {0.0f, 0.1f, 0.2f, 0.9f, 1.0f};
    caliper::HistogramOptions hist_opts;
    hist_opts.bins = 4;
    hist_opts.min = 0.0;
    hist_opts.max = 1.0;
    hist_opts.rate_hz = 0.0;
    REQUIRE(sess.histogram(caliper::TensorView::from_vector(vals), "hist", hist_opts));

    // Read the control and the segments as a viewer receives them.
    std::string why;
    auto memory = caliper_test::read_session(lo.data_dir, lo.session, &why);
    REQUIRE_MESSAGE(memory, why);
    const auto* ctl = memory.control.get();
    CHECK(ctl->magic == CALIPER_LIVE_CTL_MAGIC);
    CHECK(ctl->version == CALIPER_LIVE_PROTOCOL_VERSION);
    CHECK(ctl->client_pid == getpid());

    auto find_entry = [&](const char* name) { return memory.entry(name); };

    const auto* e_hm = find_entry("strided_hm");
    REQUIRE(e_hm != nullptr);
    CHECK(e_hm->kind == CALIPER_LIVE_KIND_HEATMAP);
    CHECK(e_hm->ndim == 2);
    CHECK(e_hm->shape[0] == 2);
    CHECK(e_hm->shape[1] == 3);
    {
        const auto segment = memory.segment(*e_hm);
        REQUIRE(segment);
        const auto* sp = static_cast<const uint8_t*>(segment.get());
        const auto* sh = reinterpret_cast<const CaliperLiveSegmentHeader*>(sp);
        CHECK(sh->magic == CALIPER_LIVE_SEG_MAGIC);
        CHECK(sh->published_slot < CALIPER_LIVE_SLOTS);
        const auto& sl = sh->slot[sh->published_slot];
        CHECK(sl.colormap == CALIPER_NET_COLORMAP_MAGMA);
        const auto* f =
            reinterpret_cast<const float*>(sp + sh->slot_offset[sh->published_slot]);
        CHECK(f[0] == doctest::Approx(1.0f));
        CHECK(f[1] == doctest::Approx(2.0f));
        CHECK(f[2] == doctest::Approx(3.0f));
        CHECK(f[3] == doctest::Approx(4.0f));
        CHECK(f[4] == doctest::Approx(5.0f));
        CHECK(f[5] == doctest::Approx(6.0f));
    }

    const auto* e_half = find_entry("half_hm");
    REQUIRE(e_half != nullptr);
    {
        const auto segment = memory.segment(*e_half);
        REQUIRE(segment);
        const auto* sp = static_cast<const uint8_t*>(segment.get());
        const auto* sh = reinterpret_cast<const CaliperLiveSegmentHeader*>(sp);
        REQUIRE(sh->published_slot < CALIPER_LIVE_SLOTS);
        const auto* f =
            reinterpret_cast<const float*>(sp + sh->slot_offset[sh->published_slot]);
        CHECK(f[0] == doctest::Approx(1.0f));
        CHECK(f[1] == doctest::Approx(2.0f));
        CHECK(f[2] == doctest::Approx(-1.0f));
        CHECK(f[3] == doctest::Approx(0.5f));
    }

    const auto* e_ser = find_entry("loss");
    REQUIRE(e_ser != nullptr);
    CHECK(e_ser->kind == CALIPER_LIVE_KIND_SERIES);
    {
        const auto segment = memory.segment(*e_ser);
        REQUIRE(segment);
        const auto* sp = static_cast<const uint8_t*>(segment.get());
        const auto* sh = reinterpret_cast<const CaliperLiveSegmentHeader*>(sp);
        const auto& sl = sh->slot[0];
        CHECK(sl.series_total == 3);
        const auto* f = reinterpret_cast<const float*>(sp + sh->slot_offset[0]);
        CHECK(f[0] == doctest::Approx(1.5f));
        CHECK(f[1] == doctest::Approx(0.75f));
        CHECK(f[2] == doctest::Approx(0.25f));
    }

    const auto* e_hist = find_entry("hist");
    REQUIRE(e_hist != nullptr);
    CHECK(e_hist->kind == CALIPER_LIVE_KIND_HISTOGRAM);
    const auto* e_pts = find_entry("pts");
    REQUIRE(e_pts);
    CHECK(e_pts->shape[1] == 3);
    CHECK(e_pts->aux_count == 3);
    const auto old_id = e_pts->view_id;
    sess.remove("pts");
    CHECK(find_entry("pts") == nullptr);
    REQUIRE(sess.show(strided, "pts", show_now));
    REQUIRE(find_entry("pts"));
    CHECK(find_entry("pts")->view_id != old_id);

    const std::string sfile = sess.local_session_file();
    sess.close_local();
    CHECK_FALSE(sess.local_open());
    CHECK_FALSE(fs::exists(sfile));
    CHECK(ctl->state == CALIPER_LIVE_SESSION_CLOSED);
}

TEST_CASE("regression: 0-D scalar and 1-D vector show() work over network and local shm") {
    const float scalar_val = 42.5f;
    const std::vector<float> vec_vals = {1.5f, -2.0f, 3.25f, 4.0f, 5.5f};

    Run sess;
    caliper::ServeOptions so;
    so.port = 0;
    so.script = "scalar_vec_test";
    sess.serve(so);

    const fs::path scratch_dir = fs::path(CALIPER_CPP_TEST_SCRATCH_DIR) / "local_scalar_vec_test";
    std::error_code ec;
    fs::remove_all(scratch_dir, ec);
    fs::create_directories(scratch_dir, ec);
    caliper::LocalOptions lo;
    lo.session = "cpp-0d1d-" + std::to_string(getpid());
    lo.script = "scalar_vec_test";
    lo.data_dir = scratch_dir.string();
    lo.write_session_file = true;
    sess.open_local(lo);
    REQUIRE(sess.local_open());

    caliper::ShowOptions show_now;
    show_now.rate_hz = 0.0;
    REQUIRE(sess.show(caliper::TensorView::from_cpu(&scalar_val, caliper::DType::F32, {}), "scalar0", show_now));
    REQUIRE(sess.show(caliper::TensorView::from_vector(vec_vals, {5}), "vec1", show_now));

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(sess.stream_url()));
    wire::Views views;
    REQUIRE(viewer.wait_for<wire::Views>(&views));

    wire::Subscribe s0;
    s0.sub = 1;
    s0.view = "scalar0";
    s0.request_id = 1;
    REQUIRE(viewer.send(s0));
    wire::ViewReply r0;
    REQUIRE(viewer.wait_for<wire::ViewReply>(&r0, [](const wire::ViewReply& r) { return r.request_id == 1; }));
    CHECK(r0.error.is_null());

    wire::Snapshot snap0;
    std::shared_ptr<const caliper_net::Bytes> raw0;
    REQUIRE(viewer.wait_for<wire::Snapshot>(
        &snap0, [](const wire::Snapshot& s) { return s.view == "scalar0"; }, &raw0));
    REQUIRE(snap0.data.shape == std::vector<int64_t>{1, 1});
    float got0 = 0.0f;
    std::memcpy(&got0, snap0.data.data, sizeof(float));
    CHECK(got0 == doctest::Approx(42.5f));

    wire::Subscribe s1;
    s1.sub = 2;
    s1.view = "vec1";
    s1.request_id = 2;
    REQUIRE(viewer.send(s1));
    wire::ViewReply r1;
    REQUIRE(viewer.wait_for<wire::ViewReply>(&r1, [](const wire::ViewReply& r) { return r.request_id == 2; }));
    CHECK(r1.error.is_null());

    wire::Snapshot snap1;
    std::shared_ptr<const caliper_net::Bytes> raw1;
    REQUIRE(viewer.wait_for<wire::Snapshot>(
        &snap1, [](const wire::Snapshot& s) { return s.view == "vec1"; }, &raw1));
    REQUIRE(snap1.data.shape == std::vector<int64_t>{1, 5});
    float got1[5];
    std::memcpy(got1, snap1.data.data, sizeof(got1));
    for (size_t i = 0; i < 5; ++i) CHECK(got1[i] == doctest::Approx(vec_vals[i]));

    std::string why;
    auto memory = caliper_test::read_session(lo.data_dir, lo.session, &why);
    REQUIRE_MESSAGE(memory, why);
    const auto shape = [&](const char* name) {
        const auto* e = memory.entry(name);
        REQUIRE(e);
        return std::vector<int64_t>(e->shape, e->shape + e->ndim);
    };
    CHECK(shape("scalar0") == std::vector<int64_t>{1, 1});
    CHECK(shape("vec1") == std::vector<int64_t>{1, 5});
    fs::remove_all(scratch_dir, ec);

    viewer.close();
    sess.close();
}
