// The viewer requests sources, tiles and slices across changes in tensor shape.
#include <caliper/caliper.hpp>
#include "caliper/live_net.h"
#include "protocol/net/json.h"
#include "protocol/net/wire.h"
#include "sending_support.h"
#include "test_viewer_helper.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

namespace {

struct Heatmap {
    std::vector<int64_t> shape;
    std::vector<float> values;
    std::vector<double> stats;
};

// The heatmap of `tensor` that a subscriber receives when it requests no data view. `options` give the default.
Heatmap show_and_read(Run& sess, caliper_test::TestViewer& viewer, uint32_t id, const caliper::TensorView& tensor,
                      const std::string& view, const caliper::ShowOptions& options) {
    REQUIRE(sess.show(tensor, view, options));  // makes the view
    wire::Subscribe sub;
    sub.sub = id;
    sub.view = view;
    sub.request_id = id;
    REQUIRE(viewer.send(sub));
    wire::ViewReply reply;
    REQUIRE(viewer.wait_for<wire::ViewReply>(&reply, [&](const wire::ViewReply& r) { return r.request_id == id; }));
    REQUIRE_MESSAGE(reply.error.is_null(), reply.error.dump());
    REQUIRE(sess.show(tensor, view, options));
    wire::Snapshot snapshot;
    std::shared_ptr<const caliper_net::Bytes> raw;
    REQUIRE(viewer.wait_for<wire::Snapshot>(
        &snapshot, [&](const wire::Snapshot& s) { return s.sub == id && s.view == view; }, &raw));
    REQUIRE(snapshot.data.is(CALIPER_NET_DTYPE_F32, 2));
    Heatmap out{snapshot.data.shape, std::vector<float>(snapshot.data.size / sizeof(float)), snapshot.stats};
    std::memcpy(out.values.data(), snapshot.data.data, snapshot.data.size);
    return out;
}

Json json(const std::string& text) {
    Json value;
    std::string error;
    REQUIRE_MESSAGE(Json::parse(text.data(), text.size(), &value, &error), error);
    return value;
}

}  // namespace

TEST_CASE("a data view request with the name of another view leaves the subscription as it is") {
    Run session;
    caliper::ServeOptions options;
    options.port = 0;
    options.script = "view_request_test";
    session.serve(options);
    caliper::ShowOptions now;
    now.rate_hz = 0.0;  // Publish both updates without a throttle.
    const auto show = [&](const std::string& name, std::vector<float> values) {
        REQUIRE(session.show(caliper::TensorView::from_vector(values, {2, 2}), name, now));
    };
    show("weights", {1, 2, 3, 4});
    show("gradients", {5, 6, 7, 8});

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(session.stream_url()));
    wire::Subscribe subscribe;
    subscribe.sub = 1;
    subscribe.view = "weights";
    subscribe.request_id = 1;
    subscribe.data_view = json(R"({"index": {"row": [1, 2]}})");
    REQUIRE(viewer.send(subscribe));
    wire::Snapshot snapshot;
    std::shared_ptr<const caliper_net::Bytes> raw;
    REQUIRE(viewer.wait_for<wire::Snapshot>(&snapshot, nullptr, &raw));
    REQUIRE(snapshot.data.shape == std::vector<int64_t>{1, 2});

    wire::ViewRequest request;
    request.request_id = 2;
    request.sub = 1;
    request.view = "gradients";
    REQUIRE(viewer.send(request));
    wire::ViewReply reply;
    REQUIRE(viewer.wait_for<wire::ViewReply>(&reply, [](const wire::ViewReply& r) { return r.request_id == 2; }));
    REQUIRE(reply.error.is_object());
    REQUIRE(reply.error.find("code"));
    CHECK(reply.error.find("code")->as_string() == CALIPER_NET_ERR_BAD_REQUEST);

    show("gradients", {5, 6, 7, 8});
    show("weights", {1, 2, 30, 40});
    REQUIRE(viewer.wait_for<wire::Snapshot>(&snapshot, nullptr, &raw));
    CHECK(snapshot.view == "weights");
    CHECK(snapshot.data.shape == std::vector<int64_t>{1, 2});
    float first = 0.0f;
    std::memcpy(&first, snapshot.data.data, sizeof(first));
    CHECK(first == 30.0f);
}

TEST_CASE("a series subscriber receives at most the retained values that its data view asks for") {
    Run session;
    caliper::ServeOptions options;
    options.port = 0;
    options.script = "backfill_test";
    session.serve(options);
    // Keep more values than either finite budget, then append one value that every subscriber must see.
    for (int i = 0; i < 5; ++i) REQUIRE(session.series(double(i), "loss"));

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(session.stream_url()));
    // The index of the first value and the count of the values that a subscription receives up to `total`.
    const auto received = [&](uint32_t sub, uint64_t total) {
        std::pair<uint64_t, int64_t> out{total, 0};
        for (wire::Series part; out.first + uint64_t(out.second) < total || !out.second;) {
            REQUIRE(viewer.wait_for<wire::Series>(&part, [&](const wire::Series& s) { return s.sub == sub; }));
            if (!out.second) out.first = part.start;
            out.second += part.values.count();
        }
        return out;
    };
    const std::map<uint32_t, std::string> data_views = {
        {1, R"({"budget": {"max_backfill": 0}})"}, {2, R"({"budget": {"max_backfill": 2}})"}, {3, "{}"}};
    for (const auto& [sub, data_view] : data_views) {
        wire::Subscribe subscribe;
        subscribe.sub = sub;
        subscribe.view = "loss";
        subscribe.request_id = sub;
        subscribe.data_view = json(data_view);
        REQUIRE(viewer.send(subscribe));
        REQUIRE(viewer.wait_for<wire::ViewReply>(
            nullptr, [&, id = sub](const wire::ViewReply& r) { return r.request_id == id && r.error.is_null(); }));
    }
    REQUIRE(session.series(5.0, "loss"));
    CHECK(received(1, 6) == std::pair<uint64_t, int64_t>{5, 1});
    CHECK(received(2, 6) == std::pair<uint64_t, int64_t>{3, 3});
    CHECK(received(3, 6) == std::pair<uint64_t, int64_t>{0, 6});

    // A new data view of an open subscription.
    wire::ViewRequest request;
    request.request_id = 4;
    request.sub = 3;
    request.view = "loss";
    request.data_view = json(R"({"budget": {"max_backfill": 1}})");
    REQUIRE(viewer.send(request));
    CHECK(received(3, 6) == std::pair<uint64_t, int64_t>{5, 1});
}

TEST_CASE("multi-source offer and VIEW_REQUEST switch sources, indices, and mosaic tiles") {
    Run sess;
    caliper::ServeOptions serve_opts;
    serve_opts.port = 0;
    serve_opts.script = "offer_test";
    sess.serve(serve_opts);

    // Source 0: (2, 2, 2) tensor with distinct values per channel
    std::vector<float> a_data = {
        1.0f, 2.0f, 3.0f, 4.0f,    // c=0
        10.0f, 20.0f, 30.0f, 40.0f // c=1
    };
    // Source 1: (2, 3) tensor
    std::vector<float> b_data = {100.0f, 200.0f, 300.0f, 400.0f, 500.0f, 600.0f};

    caliper::OfferSource s0;
    s0.name = "conv";
    s0.dims = {"channel", "h", "w"};
    s0.sizes = {2, 2, 2};
    s0.dtype = caliper::DType::F32;
    s0.getter = [&]() { return caliper::TensorView::from_vector(a_data, {2, 2, 2}); };

    caliper::OfferSource s1;
    s1.name = "fc";
    s1.dims = {"out", "in"};
    s1.sizes = {2, 3};
    s1.dtype = caliper::DType::F32;
    s1.getter = [&]() { return caliper::TensorView::from_vector(b_data, {2, 3}); };

    caliper::OfferOptions offer_opts;
    offer_opts.rate_hz = 0.0;
    sess.offer("layers", {s0, s1}, offer_opts);

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(sess.stream_url()));
    wire::Views views;
    REQUIRE(viewer.wait_for<wire::Views>(&views));
    // An offer without a default data view names no source in the view list, on each platform.
    for (const auto& vi : views.list)
        if (vi.name == "layers") CHECK_FALSE((vi.default_view.is_object() && vi.default_view.find("source")));

    // Subscribe with default data view (conv, index channel=0)
    wire::Subscribe sub;
    sub.sub = 1;
    sub.view = "layers";
    sub.request_id = 1;
    REQUIRE(viewer.send(sub));

    wire::ViewReply vr1;
    REQUIRE(viewer.wait_for<wire::ViewReply>(&vr1, [](const wire::ViewReply& r) { return r.request_id == 1; }));
    CHECK(vr1.error.is_null());
    CHECK(vr1.data_view.find("source")->as_string() == "conv");

    wire::Snapshot sn1;
    std::shared_ptr<const caliper_net::Bytes> raw1;
    REQUIRE(viewer.wait_for<wire::Snapshot>(&sn1, [](const wire::Snapshot& s) { return s.view == "layers"; }, &raw1));
    CHECK(sn1.data.shape == std::vector<int64_t>{2, 2});
    float v1[4];
    std::memcpy(v1, sn1.data.data, sizeof(v1));
    CHECK(v1[0] == doctest::Approx(1.0f));
    CHECK(v1[3] == doctest::Approx(4.0f));

    // Switch to channel=1 via VIEW_REQUEST
    wire::ViewRequest req2;
    req2.request_id = 2;
    req2.sub = 1;
    req2.view = "layers";
    req2.data_view = Json::object();
    req2.data_view.set("source", "conv");
    Json idx = Json::object();
    idx.set("channel", int64_t(1));
    req2.data_view.set("index", std::move(idx));
    REQUIRE(viewer.send(req2));

    wire::ViewReply vr2;
    REQUIRE(viewer.wait_for<wire::ViewReply>(&vr2, [](const wire::ViewReply& r) { return r.request_id == 2; }));
    CHECK(vr2.error.is_null());

    wire::Snapshot sn2;
    std::shared_ptr<const caliper_net::Bytes> raw2;
    REQUIRE(viewer.wait_for<wire::Snapshot>(&sn2, [](const wire::Snapshot& s) { return s.view == "layers"; }, &raw2));
    float v2[4];
    std::memcpy(v2, sn2.data.data, sizeof(v2));
    CHECK(v2[0] == doctest::Approx(10.0f));
    CHECK(v2[3] == doctest::Approx(40.0f));

    // Switch to tile mosaic across `channel`
    wire::ViewRequest req3;
    req3.request_id = 3;
    req3.sub = 1;
    req3.view = "layers";
    req3.data_view = Json::object();
    req3.data_view.set("source", "conv");
    req3.data_view.set("tile", "channel");
    REQUIRE(viewer.send(req3));

    wire::ViewReply vr3;
    REQUIRE(viewer.wait_for<wire::ViewReply>(&vr3, [](const wire::ViewReply& r) { return r.request_id == 3; }));
    CHECK(vr3.error.is_null());
    wire::Snapshot sn3;
    std::shared_ptr<const caliper_net::Bytes> raw3;
    REQUIRE(viewer.wait_for<wire::Snapshot>(&sn3, [](const wire::Snapshot& s) { return s.view == "layers"; }, &raw3));
    CHECK(sn3.tile.is_object());
    CHECK(sn3.data.shape == std::vector<int64_t>{2, 4});  // 1x2 tiles of 2x2

    // Switch to second source `fc`
    wire::ViewRequest req4;
    req4.request_id = 4;
    req4.sub = 1;
    req4.view = "layers";
    req4.data_view = Json::object();
    req4.data_view.set("source", "fc");
    REQUIRE(viewer.send(req4));

    wire::ViewReply vr4;
    REQUIRE(viewer.wait_for<wire::ViewReply>(&vr4, [](const wire::ViewReply& r) { return r.request_id == 4; }));
    CHECK(vr4.error.is_null());
    wire::Snapshot sn4;
    std::shared_ptr<const caliper_net::Bytes> raw4;
    REQUIRE(viewer.wait_for<wire::Snapshot>(&sn4, [](const wire::Snapshot& s) { return s.view == "layers"; }, &raw4));
    CHECK(sn4.data.shape == std::vector<int64_t>{2, 3});
    float v4[6];
    std::memcpy(v4, sn4.data.data, sizeof(v4));
    CHECK(v4[0] == doctest::Approx(100.0f));
    CHECK(v4[5] == doctest::Approx(600.0f));

    // Invalid VIEW_REQUEST returns bad_data_view error
    wire::ViewRequest req_bad;
    req_bad.request_id = 5;
    req_bad.sub = 1;
    req_bad.view = "layers";
    req_bad.data_view = Json::object();
    req_bad.data_view.set("source", "nonexistent");
    REQUIRE(viewer.send(req_bad));

    wire::ViewReply vr_bad;
    REQUIRE(viewer.wait_for<wire::ViewReply>(&vr_bad, [](const wire::ViewReply& r) { return r.request_id == 5; }));
    CHECK(vr_bad.error.is_object());
    CHECK(vr_bad.error.find("code")->as_string() == CALIPER_NET_ERR_BAD_DATA_VIEW);

    viewer.close();
    sess.close();
}

TEST_CASE("image pooling uses the nearest even channel byte from caliper._dataview.apply") {
    std::ifstream file(std::string(CALIPER_WIRE_FIXTURES_DIR) + "/image_pool.txt");
    REQUIRE(file.good());
    // Four RGBA pixels, then the single pixel from the Caliper Py view.
    const std::vector<uint8_t> rgba((std::istream_iterator<unsigned>(file)), std::istream_iterator<unsigned>());
    REQUIRE(rgba.size() == 20);

    Run sess;
    caliper::ServeOptions server;
    server.port = 0;
    sess.serve(server);
    caliper::ShowOptions opts;
    opts.data_view_json = R"({"budget":{"max_extent":1}})";
    REQUIRE(sess.show(caliper::TensorView::from_cpu(rgba.data(), caliper::DType::U8, {2, 2, 4}), "tile", opts));

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(sess.stream_url()));
    wire::Subscribe sub;
    sub.sub = 1;
    sub.request_id = 1;
    sub.view = "tile";
    REQUIRE(viewer.send(sub));
    wire::Snapshot snap;
    std::shared_ptr<const caliper_net::Bytes> raw;
    REQUIRE(viewer.wait_for<wire::Snapshot>(&snap, [&](const wire::Snapshot& s) { return s.sub == sub.sub; }, &raw));
    REQUIRE(snap.data.shape == std::vector<int64_t>{1, 1, 4});
    REQUIRE(snap.data.size == 4);
    CHECK(std::equal(rgba.begin() + 16, rgba.end(), snap.data.data));
}

TEST_CASE("regression: non-square HWC/CHW images, range slice data_view, and 4-D image batch") {
    Run sess;
    caliper::ServeOptions so;
    so.port = 0;
    so.script = "image_regression_test";
    sess.serve(so);

    constexpr int H = 6;
    constexpr int W = 10;
    auto px_rgb = [](int y, int x) -> std::array<uint8_t, 3> {
        return {static_cast<uint8_t>(y * 30 + x), static_cast<uint8_t>(100 + y * 10 + x),
                static_cast<uint8_t>(200 - y * 15 - x)};
    };

    // HWC (6, 10, 3)
    std::vector<uint8_t> hwc(static_cast<size_t>(H * W * 3));
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const auto c = px_rgb(y, x);
            const size_t base = static_cast<size_t>((y * W + x) * 3);
            hwc[base + 0] = c[0];
            hwc[base + 1] = c[1];
            hwc[base + 2] = c[2];
        }
    }

    // CHW (3, 6, 10)
    std::vector<uint8_t> chw(static_cast<size_t>(3 * H * W));
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const auto c = px_rgb(y, x);
            for (int ch = 0; ch < 3; ++ch) {
                chw[static_cast<size_t>((ch * H + y) * W + x)] = c[static_cast<size_t>(ch)];
            }
        }
    }

    // 4-D HWC batch (2, 6, 10, 3): frame 1 has R += 1
    std::vector<uint8_t> batch(static_cast<size_t>(2 * H * W * 3), 0);
    std::memcpy(batch.data(), hwc.data(), hwc.size());
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const auto c = px_rgb(y, x);
            const size_t base = hwc.size() + static_cast<size_t>((y * W + x) * 3);
            batch[base + 0] = static_cast<uint8_t>(c[0] + 1);
            batch[base + 1] = c[1];
            batch[base + 2] = c[2];
        }
    }

    caliper::ShowOptions show_now;
    show_now.rate_hz = 0.0;
    REQUIRE(sess.show(caliper::TensorView::from_vector(hwc, {H, W, 3}), "img_hwc", show_now));
    REQUIRE(sess.show(caliper::TensorView::from_vector(chw, {3, H, W}), "img_chw", show_now));
    REQUIRE(sess.show(caliper::TensorView::from_vector(batch, {2, H, W, 3}), "img_batch", show_now));

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(sess.stream_url()));
    wire::Views views;
    REQUIRE(viewer.wait_for<wire::Views>(&views));

    // Verify VIEWS omits channel axis from image dims and announces height=6, width=10.
    auto check_image_view_entry = [&](const std::string& name, size_t expected_dims) {
        const wire::ViewInfo* found = nullptr;
        for (const auto& vi : views.list) {
            if (vi.name == name) {
                found = &vi;
                break;
            }
        }
        REQUIRE(found != nullptr);
        CHECK(found->kind == CALIPER_NET_KIND_IMAGE);
        REQUIRE(found->sources.size() == 1);
        const auto& dims = found->sources[0].dims;
        REQUIRE(dims.size() == expected_dims);
        const auto& dh = dims[expected_dims - 2];
        const auto& dw = dims[expected_dims - 1];
        CHECK(dh.name == "height");
        CHECK(dh.size == static_cast<uint64_t>(H));
        CHECK(dw.name == "width");
        CHECK(dw.size == static_cast<uint64_t>(W));
    };
    check_image_view_entry("img_hwc", 2);
    check_image_view_entry("img_chw", 2);
    check_image_view_entry("img_batch", 3);

    auto verify_full_and_slice = [&](uint32_t sub_id, const std::string& view_name, uint32_t req_base) {
        wire::Subscribe sub;
        sub.sub = sub_id;
        sub.view = view_name;
        sub.request_id = req_base;
        REQUIRE(viewer.send(sub));

        wire::Snapshot full;
        std::shared_ptr<const caliper_net::Bytes> raw_full;
        REQUIRE(viewer.wait_for<wire::Snapshot>(
            &full, [&](const wire::Snapshot& s) { return s.sub == sub_id && s.view == view_name; }, &raw_full));
        CHECK(full.kind == CALIPER_NET_KIND_IMAGE);
        CHECK(full.data.dtype == CALIPER_NET_DTYPE_U8);
        REQUIRE(full.data.shape == std::vector<int64_t>{H, W, 4});
        REQUIRE(full.data.size == static_cast<size_t>(H * W * 4));
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                const auto c = px_rgb(y, x);
                const size_t off = static_cast<size_t>((y * W + x) * 4);
                CHECK(full.data.data[off + 0] == c[0]);
                CHECK(full.data.data[off + 1] == c[1]);
                CHECK(full.data.data[off + 2] == c[2]);
                CHECK(full.data.data[off + 3] == 255);
            }
        }

        // Request non-square range slice height=[1,5), width=[2,8) -> (4, 6, 4)
        wire::ViewRequest vr;
        vr.request_id = req_base + 1;
        vr.sub = sub_id;
        vr.view = view_name;
        Json dv = Json::object();
        Json rng = Json::object();
        Json hr = Json::array();
        hr.push(int64_t(1));
        hr.push(int64_t(5));
        Json wr = Json::array();
        wr.push(int64_t(2));
        wr.push(int64_t(8));
        rng.set("height", std::move(hr));
        rng.set("width", std::move(wr));
        dv.set("index", std::move(rng));
        vr.data_view = std::move(dv);
        REQUIRE(viewer.send(vr));

        wire::ViewReply rep;
        REQUIRE(viewer.wait_for<wire::ViewReply>(
            &rep, [&](const wire::ViewReply& r) { return r.request_id == req_base + 1; }));
        CHECK(rep.error.is_null());

        wire::Snapshot sliced;
        std::shared_ptr<const caliper_net::Bytes> raw_sl;
        REQUIRE(viewer.wait_for<wire::Snapshot>(
            &sliced,
            [&](const wire::Snapshot& s) {
                return s.sub == sub_id && s.view == view_name && s.data.shape == std::vector<int64_t>{4, 6, 4};
            },
            &raw_sl));
        REQUIRE(sliced.data.size == static_cast<size_t>(4 * 6 * 4));
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 6; ++x) {
                const auto c = px_rgb(y + 1, x + 2);
                const size_t off = static_cast<size_t>((y * 6 + x) * 4);
                CHECK(sliced.data.data[off + 0] == c[0]);
                CHECK(sliced.data.data[off + 1] == c[1]);
                CHECK(sliced.data.data[off + 2] == c[2]);
                CHECK(sliced.data.data[off + 3] == 255);
            }
        }
    };

    verify_full_and_slice(1, "img_hwc", 10);
    verify_full_and_slice(2, "img_chw", 20);

    // Subscribe to 4-D batch frame 1 via index: {dim0: 1}
    wire::Subscribe sub_b;
    sub_b.sub = 3;
    sub_b.view = "img_batch";
    sub_b.request_id = 30;
    Json bdv = Json::object();
    Json bidx = Json::object();
    bidx.set("dim0", int64_t(1));
    bdv.set("index", std::move(bidx));
    sub_b.data_view = std::move(bdv);
    REQUIRE(viewer.send(sub_b));

    wire::Snapshot bsnap;
    std::shared_ptr<const caliper_net::Bytes> raw_b;
    REQUIRE(viewer.wait_for<wire::Snapshot>(
        &bsnap, [](const wire::Snapshot& s) { return s.sub == 3 && s.view == "img_batch"; }, &raw_b));
    REQUIRE(bsnap.data.shape == std::vector<int64_t>{H, W, 4});
    const auto c00 = px_rgb(0, 0);
    CHECK(bsnap.data.data[0] == static_cast<uint8_t>(c00[0] + 1));
    CHECK(bsnap.data.data[1] == c00[1]);
    CHECK(bsnap.data.data[2] == c00[2]);
    CHECK(bsnap.data.data[3] == 255);

    viewer.close();
    sess.close();
}

TEST_CASE("show() reconciles stale subscriber data_view on rank/shape change without throwing") {
    Run sess;
    caliper::ServeOptions serve_opts;
    serve_opts.port = 0;
    serve_opts.script = "stale_dv_regression";
    sess.serve(serve_opts);

    // 1. Publish a 3-D tiled heatmap (same shape/view pattern as conv1 probe activations).
    std::vector<float> act3d(10 * 4 * 4, 1.0f);
    caliper::ShowOptions opts3d;
    opts3d.dims = {"channel", "height", "width"};
    opts3d.data_view_json = R"({"tile":"channel"})";
    opts3d.rate_hz = 0.0;
    REQUIRE(sess.show(caliper::TensorView::from_vector(act3d, {10, 4, 4}), "conv1.act", opts3d));

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(sess.stream_url()));
    wire::Views views1;
    REQUIRE(viewer.wait_for<wire::Views>(&views1));

    // Subscribe to the 3-D tiled view so the subscriber group holds {"source":"default","tile":"channel"}.
    wire::Subscribe sub;
    sub.sub = 1;
    sub.view = "conv1.act";
    sub.request_id = 1;
    REQUIRE(viewer.send(sub));

    wire::ViewReply vr1;
    REQUIRE(viewer.wait_for<wire::ViewReply>(&vr1, [](const wire::ViewReply& r) { return r.request_id == 1; }));
    REQUIRE(vr1.error.is_null());
    REQUIRE(vr1.data_view.find("tile") != nullptr);
    CHECK(vr1.data_view.find("tile")->as_string() == "channel");

    wire::Snapshot sn1;
    std::shared_ptr<const caliper_net::Bytes> raw1;
    REQUIRE(viewer.wait_for<wire::Snapshot>(&sn1, [](const wire::Snapshot& s) { return s.view == "conv1.act"; }, &raw1));
    CHECK(sn1.data.shape.size() == 2);
    const uint64_t seq1 = sn1.seq;

    // 2. Replace the same view name with a 4-D tensor where {"tile":"channel"} is invalid.
    // Must not throw DataViewError into the producer; must fall back to the new default layout.
    std::vector<float> act4d(2 * 10 * 4 * 4, 2.5f);
    caliper::ShowOptions opts4d;
    opts4d.dims = {"batch", "channel", "height", "width"};
    opts4d.rate_hz = 0.0;
    CHECK_NOTHROW(REQUIRE(
        sess.show(caliper::TensorView::from_vector(act4d, {2, 10, 4, 4}), "conv1.act", opts4d)));

    wire::Snapshot sn2;
    std::shared_ptr<const caliper_net::Bytes> raw2;
    REQUIRE(viewer.wait_for<wire::Snapshot>(
        &sn2, [&](const wire::Snapshot& s) { return s.view == "conv1.act" && s.seq > seq1; }, &raw2));
    CHECK(sn2.data.shape == std::vector<int64_t>{4, 4});
    const uint64_t seq2 = sn2.seq;

    // 3. Replace again with a 2-D tensor with completely different dimension names.
    std::vector<float> mat2d(3 * 5, 4.0f);
    caliper::ShowOptions opts2d;
    opts2d.dims = {"row", "col"};
    opts2d.rate_hz = 0.0;
    CHECK_NOTHROW(REQUIRE(sess.show(caliper::TensorView::from_vector(mat2d, {3, 5}), "conv1.act", opts2d)));

    wire::Snapshot sn3;
    std::shared_ptr<const caliper_net::Bytes> raw3;
    REQUIRE(viewer.wait_for<wire::Snapshot>(
        &sn3, [&](const wire::Snapshot& s) { return s.view == "conv1.act" && s.seq > seq2; }, &raw3));
    CHECK(sn3.data.shape == std::vector<int64_t>{3, 5});

    viewer.close();
    sess.close();
}

TEST_CASE("a NaN value makes the result of its reduction and of its pooled cell NaN") {
    Run sess;
    caliper::ServeOptions serve_opts;
    serve_opts.port = 0;
    serve_opts.script = "nan_test";
    sess.serve(serve_opts);

    const float nan = std::nanf("");
    // The operation, its result over 2, 3 and 4, and its results over 3, 5 and 7 and over 7 and 9.
    struct Operation {
        std::string name;
        float reduced;
        std::vector<float> pooled;
    };
    const std::vector<Operation> operations = {
        {CALIPER_NET_REDUCE_MEAN, 3.0f, {5.0f, 8.0f}}, {CALIPER_NET_REDUCE_SUM, 9.0f, {}},
        {CALIPER_NET_REDUCE_MAX, 4.0f, {7.0f, 9.0f}},  {CALIPER_NET_REDUCE_MIN, 2.0f, {3.0f, 7.0f}},
        {CALIPER_NET_REDUCE_NORM, std::sqrt(29.0f), {}},
    };
    const std::vector<float> samples = {nan, 2.0f, 1.0f, 3.0f, 3.0f, 4.0f};
    const std::vector<float> line = {nan, 3.0f, 5.0f, 7.0f, 9.0f};

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(sess.stream_url()));
    uint32_t sub = 0;
    for (const Operation& op : operations) {
        CAPTURE(op.name);
        caliper::ShowOptions reduce;
        reduce.rate_hz = 0.0;
        reduce.dims = {"row", "sample", "col"};
        reduce.data_view_json = R"({"reduce":{"sample":")" + op.name + R"("}})";
        const Heatmap reduced = show_and_read(sess, viewer, ++sub, caliper::TensorView::from_vector(samples, {1, 3, 2}),
                                              "reduce " + op.name, reduce);
        REQUIRE(reduced.shape == std::vector<int64_t>{1, 2});
        CHECK(std::isnan(reduced.values[0]));
        CHECK(reduced.values[1] == doctest::Approx(op.reduced));

        if (op.pooled.empty()) continue;  // a pooled cell has no sum and no norm
        caliper::ShowOptions pool;
        pool.rate_hz = 0.0;
        pool.dims = {"row", "col"};
        pool.data_view_json = R"({"budget":{"max_extent":3,"pool":")" + op.name + R"("}})";
        const Heatmap pooled = show_and_read(sess, viewer, ++sub, caliper::TensorView::from_vector(line, {1, 5}),
                                             "pool " + op.name, pool);
        REQUIRE(pooled.shape == std::vector<int64_t>{1, 3});
        CHECK(std::isnan(pooled.values[0]));
        CHECK(pooled.values[1] == op.pooled[0]);
        CHECK(pooled.values[2] == op.pooled[1]);
    }

    viewer.close();
    sess.close();
}

TEST_CASE("a pooled heatmap reports the range of its values before the pool") {
    Run sess;
    caliper::ServeOptions serve_opts;
    serve_opts.port = 0;
    serve_opts.script = "range_test";
    sess.serve(serve_opts);

    // The mean of the two samples is -10, 20, 7 and 9. The samples alone reach from -110 to 120.
    const std::vector<float> samples = {-110.0f, -80.0f, -93.0f, -91.0f, 90.0f, 120.0f, 107.0f, 109.0f};
    caliper::ShowOptions plain;
    plain.rate_hz = 0.0;
    plain.dims = {"sample", "row", "col"};
    plain.data_view_json = R"({"reduce":{"sample":"mean"},"budget":{"max_extent":2}})";

    // Three channels leave one cell of the 2 by 2 mosaic empty.
    const std::vector<float> channels = {-10.0f, 20.0f, 7.0f, 9.0f, 1.0f, 1.0f, 1.0f, 1.0f, 2.0f, 2.0f, 2.0f, 2.0f};
    caliper::ShowOptions tiled;
    tiled.rate_hz = 0.0;
    tiled.dims = {"channel", "row", "col"};
    tiled.data_view_json = R"({"tile":"channel","budget":{"max_extent":4}})";

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(sess.stream_url()));
    const Heatmap pooled =
        show_and_read(sess, viewer, 1, caliper::TensorView::from_vector(samples, {2, 1, 4}), "plain", plain);
    CHECK(pooled.values == std::vector<float>{5.0f, 8.0f});
    CHECK(pooled.stats == std::vector<double>{-10.0, 20.0});

    const Heatmap mosaic =
        show_and_read(sess, viewer, 2, caliper::TensorView::from_vector(channels, {3, 1, 4}), "tiled", tiled);
    REQUIRE(mosaic.shape == std::vector<int64_t>{2, 4});
    CHECK(std::vector<float>(mosaic.values.begin(), mosaic.values.begin() + 6) ==
          std::vector<float>{5.0f, 8.0f, 1.0f, 1.0f, 2.0f, 2.0f});
    CHECK(std::isnan(mosaic.values[6]));
    CHECK(std::isnan(mosaic.values[7]));
    CHECK(mosaic.stats == std::vector<double>{-10.0, 20.0});

    viewer.close();
    sess.close();
}

TEST_CASE("the leading dims that a default data view neither reduces nor tiles get index 0") {
    Run sess;
    caliper::ServeOptions serve_opts;
    serve_opts.port = 0;
    serve_opts.script = "leading_test";
    sess.serve(serve_opts);

    // Two batches of three samples of one row with two columns. The mean of a batch is 2 and 4, then 20 and 40.
    const std::vector<float> values = {1.0f,  3.0f,  2.0f,  4.0f,  3.0f,  5.0f,
                                       10.0f, 30.0f, 20.0f, 40.0f, 30.0f, 50.0f};
    const caliper::TensorView tensor = caliper::TensorView::from_vector(values, {2, 3, 1, 2});
    caliper::ShowOptions options;
    options.rate_hz = 0.0;
    options.dims = {"batch", "sample", "row", "col"};
    std::vector<int64_t> shape;
    std::vector<float> shown;
    SUBCASE("a reduction") {
        options.data_view_json = R"({"reduce":{"sample":"mean"}})";
        shape = {1, 2};
        shown = {2.0f, 4.0f};
    }
    SUBCASE("a reduction with an index of its own") {
        options.data_view_json = R"({"index":{"batch":1},"reduce":{"sample":"mean"}})";
        shape = {1, 2};
        shown = {20.0f, 40.0f};
    }
    // The mosaic of three samples has two columns of cells, thus its fourth cell is empty.
    SUBCASE("a tile") {
        options.data_view_json = R"({"tile":"sample"})";
        shape = {2, 4};
        shown = {1.0f, 3.0f, 2.0f, 4.0f, 3.0f, 5.0f};
    }
    SUBCASE("a tile with an index of its own") {
        options.data_view_json = R"({"index":{"batch":1},"tile":"sample"})";
        shape = {2, 4};
        shown = {10.0f, 30.0f, 20.0f, 40.0f, 30.0f, 50.0f};
    }

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(sess.stream_url()));
    const Heatmap heatmap = show_and_read(sess, viewer, 1, tensor, "leading", options);
    CHECK(heatmap.shape == shape);
    REQUIRE(heatmap.values.size() >= shown.size());
    CHECK(std::vector<float>(heatmap.values.begin(), heatmap.values.begin() + shown.size()) == shown);

    viewer.close();
    sess.close();
}

TEST_CASE("a histogram with a reduction keeps each other dim") {
    Run sess;
    caliper::ServeOptions serve_opts;
    serve_opts.port = 0;
    serve_opts.script = "histogram_test";
    sess.serve(serve_opts);

    const std::vector<float> values(2 * 3 * 2 * 2, 1.0f);
    caliper::OfferSource source;
    source.name = "activation";
    source.dims = {"batch", "sample", "row", "col"};
    source.sizes = {2, 3, 2, 2};
    source.dtype = caliper::DType::F32;
    source.getter = [&] { return caliper::TensorView::from_vector(values, {2, 3, 2, 2}); };
    caliper::OfferOptions options;
    options.kind = caliper::ViewKind::Histogram;
    options.rate_hz = 0.0;
    options.default_data_view_json = R"({"reduce":{"sample":"mean"}})";
    sess.offer("distribution", {source}, options);

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(sess.stream_url()));
    wire::Subscribe sub;
    sub.sub = 1;
    sub.view = "distribution";
    sub.request_id = 1;
    REQUIRE(viewer.send(sub));
    wire::Snapshot snapshot;
    std::shared_ptr<const caliper_net::Bytes> raw;
    REQUIRE(viewer.wait_for<wire::Snapshot>(
        &snapshot, [](const wire::Snapshot& s) { return s.view == "distribution"; }, &raw));
    REQUIRE(snapshot.data.is(CALIPER_NET_DTYPE_F32, 1));
    std::vector<float> counts(snapshot.data.size / sizeof(float));
    std::memcpy(counts.data(), snapshot.data.data, snapshot.data.size);
    CHECK(std::accumulate(counts.begin(), counts.end(), 0.0f) == 2 * 2 * 2);

    viewer.close();
    sess.close();
}

TEST_CASE("a zoom of a heatmap keeps the range of the index and the reduction") {
    Run sess;
    caliper::ServeOptions serve_opts;
    serve_opts.port = 0;
    serve_opts.script = "zoom_test";
    sess.serve(serve_opts);
    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(sess.stream_url()));

    const float nan = std::numeric_limits<float>::quiet_NaN(), infinity = std::numeric_limits<float>::infinity();
    uint32_t id = 0;
    caliper::ShowOptions options;
    options.rate_hz = 0.0;
    options.dims = {"row", "col"};
    for (float missing : {nan, infinity}) {
        // Only the first row contains the minimum.
        const std::vector<float> data = {missing, -10.0f, 20.0f, 7.0f};
        const auto tensor = caliper::TensorView::from_vector(data, {2, 2});
        for (bool zoom : {false, true}) {
            options.data_view_json = zoom ? R"({"index":{"row":[1,2]}})" : "{}";
            ++id;
            const Heatmap heatmap = show_and_read(sess, viewer, id, tensor, "zoom " + std::to_string(id), options);
            CHECK(heatmap.shape == std::vector<int64_t>{zoom ? 1 : 2, 2});
            CHECK(heatmap.stats == std::vector<double>{-10.0, 20.0});
        }
    }

    // Head 0 holds 0 to 3, and head 1 holds 10 to 40.
    const std::vector<float> heads = {0.0f, 1.0f, 2.0f, 3.0f, 10.0f, 20.0f, 30.0f, 40.0f};
    const auto tensor = caliper::TensorView::from_vector(heads, {2, 2, 2});
    options.dims = {"head", "row", "col"};
    const struct {
        const char* name;
        const char* view;
        std::vector<float> values;
        std::vector<double> range;
    } cases[] = {
        {"index", R"({"index":{"head":1}})", {10.0f, 20.0f, 30.0f, 40.0f}, {10.0, 40.0}},
        {"index and zoom", R"({"index":{"head":1,"row":[0,1]}})", {10.0f, 20.0f}, {10.0, 40.0}},
        {"reduction", R"({"reduce":{"head":"mean"}})", {5.0f, 10.5f, 16.0f, 21.5f}, {5.0, 21.5}},
        {"reduction and zoom", R"({"index":{"row":[0,1]},"reduce":{"head":"mean"}})", {5.0f, 10.5f}, {5.0, 21.5}},
        // A range on the dim that the reduction removes selects data, and it is no zoom.
        {"part of a reduction", R"({"index":{"head":[1,2]},"reduce":{"head":"mean"}})",
         {10.0f, 20.0f, 30.0f, 40.0f}, {10.0, 40.0}},
        {"tiles and zoom", R"({"index":{"row":[0,1]},"tile":"head"})", {0.0f, 1.0f, 10.0f, 20.0f}, {0.0, 40.0}},
        {"pool and zoom", R"({"index":{"head":1,"row":[0,1]},"budget":{"max_extent":1}})", {15.0f}, {10.0, 40.0}},
    };
    for (const auto& c : cases) {
        const std::string name = c.name;
        CAPTURE(name);
        options.data_view_json = c.view;
        ++id;
        const Heatmap heatmap = show_and_read(sess, viewer, id, tensor, "zoom " + std::to_string(id), options);
        CHECK(heatmap.values == c.values);
        CHECK(heatmap.stats == c.range);
    }

    viewer.close();
    sess.close();
}
