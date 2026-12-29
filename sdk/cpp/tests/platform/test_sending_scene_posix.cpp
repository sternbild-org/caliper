// The viewer checks the parts of a scene, the items that the default budget keeps, and the removal of a subtree.
#include <caliper/caliper.hpp>
#include "protocol/net/wire.h"
#include "sending_support.h"
#include "test_viewer_helper.h"
#include "wire_support.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <map>
#include <numeric>
#include <string>
#include <vector>

TEST_CASE("the default budget of a scene keeps the items of the wire vectors") {
    const Json cases = read_json(fixtures_dir() / "v3_2" / "scene_budget.json");
    const auto integer = [](const Json& of, const char* key) { return int64_t(json_u64(of, key)); };

    Run session;
    caliper::ServeOptions options;
    options.port = 0;
    options.script = "scene_budget_test";
    session.serve(options);
    auto scene = session.scene("room", true);
    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(session.stream_url()));
    wire::Subscribe subscribe;
    subscribe.sub = subscribe.request_id = 1;
    subscribe.view = "room";
    REQUIRE(viewer.send(subscribe));
    REQUIRE(viewer.wait_for<wire::SceneClear>(nullptr, [](const wire::SceneClear& c) { return c.reset; }));

    for (const Json& expected : cases.items())
        for (const bool with_values : {false, true}) {
            const std::string part = expected.find("part")->as_string();
            const bool points = part == "points", segments = part == "segments";
            CAPTURE(part);
            CAPTURE(integer(expected, "count"));
            CAPTURE(with_values);
            // Each array holds the number of its row.
            const int64_t rows = integer(expected, "count") * (segments ? 2 : 1);
            std::vector<float> positions, values, radii;
            std::vector<uint8_t> colors;
            std::vector<int32_t> ids;
            for (int32_t row = 0; row < rows; ++row) {
                positions.insert(positions.end(), 3, float(row));
                values.push_back(float(row));
                radii.push_back(float(row + 1));
                colors.insert(colors.end(), {uint8_t(row), uint8_t(row >> 8), uint8_t(row >> 16), 255});
                ids.push_back(row);
            }
            const auto view = caliper::TensorView::from_vector(positions, {rows, 3});
            const auto color = [&](auto& call) {
                call.rate_hz = 0.0;
                if (with_values) call.values = caliper::TensorView::from_vector(values);
                else call.colors = caliper::TensorView::from_vector(colors, {rows, 4});
            };
            const std::vector<int32_t> strip = {int32_t(rows)};
            if (points) {
                caliper::ScenePointsOptions call;
                color(call);
                call.radii = caliper::TensorView::from_vector(radii);
                call.class_ids = caliper::TensorView::from_vector(ids);
                REQUIRE(scene.points("cloud", view, call));
            } else {
                caliper::SceneLinesOptions call;
                color(call);
                call.mode = part;
                if (!segments) call.strip_lengths = caliper::TensorView::from_vector(strip);
                REQUIRE(scene.lines("path", view, call));
            }

            std::map<std::string, std::vector<uint8_t>> resources;
            wire::SceneUpdate update;
            for (bool done = false; !done;) {
                caliper_test::ReceivedFrame frame;
                REQUIRE(viewer.wait_for_any(&frame));
                if (const auto* r = std::get_if<wire::Resource>(&frame.msg))
                    resources[r->resource].assign(r->data.data, r->data.data + r->data.size);
                if (const auto* u = std::get_if<wire::SceneUpdate>(&frame.msg)) {
                    update = *u;
                    done = true;
                }
            }
            CHECK(update.axes == *expected.find("axes"));

            struct Column {
                const std::vector<uint8_t>& bytes;
                size_t stride, offset;
                uint32_t bits(size_t row) const {
                    uint32_t out = 0;
                    std::memcpy(&out, bytes.data() + row * stride + offset, sizeof(out));
                    return out;
                }
                int64_t number(size_t row) const {
                    const uint32_t raw = bits(row);
                    float out = 0.0f;
                    std::memcpy(&out, &raw, sizeof(out));
                    return int64_t(out);
                }
            };
            const Column position = points ? Column{resources["points"], 32, 0}
                                           : Column{resources["source_positions"], 12, 0};
            const Column paint = points ? Column{resources["points"], 32, 16}
                                        : Column{resources[with_values ? "source_values" : "source_colors"], 4, 0};
            const size_t size = size_t(integer(expected, "size"));
            const size_t kept_rows = size * (segments ? 2 : 1);
            REQUIRE(position.bytes.size() == kept_rows * position.stride);
            REQUIRE(paint.bytes.size() == kept_rows * paint.stride);
            if (points) REQUIRE(resources["source_class_ids"].size() == kept_rows * 4);
            std::vector<int64_t> items;
            size_t alike = 0;
            for (size_t row = 0; row < kept_rows; ++row) {
                const int64_t number = position.number(row);
                if (!segments || row % 2 == 0) items.push_back(segments ? number / 2 : number);
                bool same = !segments || number == items.back() * 2 + int64_t(row % 2);
                same = same && (with_values ? paint.number(row) : int64_t(paint.bits(row) & 0xffffff)) == number;
                if (points)
                    same = same && Column{resources["points"], 32, 12}.number(row) == number + 1 &&
                           Column{resources["source_class_ids"], 4, 0}.bits(row) == uint32_t(number);
                alike += same;
            }
            CHECK(alike == kept_rows);
            Json listed = Json::array();
            for (size_t i = 0; i < items.size(); i += 10000) listed.push(items[i]);
            CHECK(listed == *expected.find("each_10000th_item"));
            CHECK(items.back() == integer(expected, "last_item"));
            CHECK(std::accumulate(items.begin(), items.end(), int64_t(0)) == integer(expected, "sum_of_items"));
        }
}

TEST_CASE("Scene packs all 3.2 piece primitives and clear removes state") {
    Run sess;
    caliper::ServeOptions serve_opts;
    serve_opts.port = 0;
    serve_opts.script = "scene_test";
    sess.serve(serve_opts);
    auto sc = sess.scene("all_parts", true);

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(sess.stream_url()));
    wire::Views views;
    REQUIRE(viewer.wait_for<wire::Views>(&views));

    wire::Subscribe sub;
    sub.sub = 1;
    sub.view = "all_parts";
    sub.request_id = 1;
    REQUIRE(viewer.send(sub));
    wire::SceneClear init_clear;
    REQUIRE(viewer.wait_for<wire::SceneClear>(&init_clear, [](const wire::SceneClear& c) { return c.reset; }));
    CHECK(sc.watched());

    // Points
    std::vector<float> p3 = {0, 0, 0, 1, 2, 3};
    std::vector<float> pval = {0.1f, 0.9f};
    caliper::ScenePointsOptions sp_opts;
    sp_opts.values = caliper::TensorView::from_vector(pval);
    sp_opts.rate_hz = 0.0;
    REQUIRE(sc.points("p", caliper::TensorView::from_vector(p3, {2, 3}), sp_opts));
    wire::SceneUpdate u_pts;
    REQUIRE(viewer.wait_for<wire::SceneUpdate>(&u_pts, [](const wire::SceneUpdate& u) { return u.part == "points"; }));
    CHECK(u_pts.piece.find("name")->as_string() == "points");

    // Lines
    std::vector<float> l3 = {0, 0, 0, 1, 0, 0, 1, 0, 0, 1, 1, 0};
    caliper::SceneLinesOptions sl_opts;
    sl_opts.mode = "segments";
    sl_opts.rate_hz = 0.0;
    REQUIRE(sc.lines("l", caliper::TensorView::from_vector(l3, {4, 3}), sl_opts));
    wire::SceneUpdate u_lines;
    REQUIRE(viewer.wait_for<wire::SceneUpdate>(&u_lines, [](const wire::SceneUpdate& u) { return u.part == "lines"; }));
    CHECK(u_lines.piece.find("name")->as_string() == "lines");

    // Arrows
    std::vector<float> orig = {0, 0, 0};
    std::vector<float> vec = {0, 1, 0};
    caliper::SceneArrowsOptions sa_opts;
    sa_opts.rate_hz = 0.0;
    REQUIRE(sc.arrows("a", caliper::TensorView::from_vector(orig, {1, 3}),
                      caliper::TensorView::from_vector(vec, {1, 3}), sa_opts));
    wire::SceneUpdate u_arr;
    REQUIRE(viewer.wait_for<wire::SceneUpdate>(&u_arr, [](const wire::SceneUpdate& u) { return u.part == "arrows"; }));
    CHECK(u_arr.piece.find("name")->as_string() == "arrows");

    // Mesh
    std::vector<float> mpos = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    std::vector<int32_t> midx = {0, 1, 2};
    caliper::SceneMeshOptions sm_opts;
    sm_opts.indices = caliper::TensorView::from_vector(midx, {1, 3});
    sm_opts.rate_hz = 0.0;
    REQUIRE(sc.mesh("m", caliper::TensorView::from_vector(mpos, {3, 3}), sm_opts));
    wire::SceneUpdate u_mesh;
    REQUIRE(viewer.wait_for<wire::SceneUpdate>(&u_mesh, [](const wire::SceneUpdate& u) { return u.part == "mesh"; }));
    CHECK(u_mesh.piece.find("name")->as_string() == "mesh");

    // Camera + image + depth + segmentation
    caliper::SceneCameraOptions cam;
    cam.fx = 500.0;
    cam.fy = 500.0;
    cam.cx = 320.0;
    cam.cy = 240.0;
    cam.width = 640;
    cam.height = 480;
    REQUIRE(sc.camera("cam", cam));
    wire::SceneUpdate u_cam;
    REQUIRE(viewer.wait_for<wire::SceneUpdate>(&u_cam, [](const wire::SceneUpdate& u) { return u.part == "camera"; }));

    std::vector<uint8_t> rgba(2 * 2 * 4, 200);
    caliper::SceneImageOptions si_opts;
    si_opts.rate_hz = 0.0;
    REQUIRE(sc.image("cam/rgb", caliper::TensorView::from_vector(rgba, {2, 2, 4}), si_opts));
    wire::SceneUpdate u_img;
    REQUIRE(viewer.wait_for<wire::SceneUpdate>(
        &u_img, [](const wire::SceneUpdate& u) { return u.part == "image" && u.path == "cam/rgb"; }));
    CHECK(u_img.piece.find("name")->as_string() == "image");

    std::vector<float> dep = {1.0f, 2.0f, 3.0f, 4.0f};
    caliper::SceneDepthOptions sd_opts;
    sd_opts.rate_hz = 0.0;
    REQUIRE(sc.depth("cam/depth", caliper::TensorView::from_vector(dep, {2, 2}), sd_opts));
    wire::SceneUpdate u_dep;
    REQUIRE(viewer.wait_for<wire::SceneUpdate>(
        &u_dep, [](const wire::SceneUpdate& u) { return u.part == "image" && u.path == "cam/depth"; }));
    CHECK(u_dep.piece.find("name")->as_string() == "depth");

    std::vector<uint8_t> seg = {0, 1, 2, 3};
    caliper::SceneSegmentationOptions ss_opts;
    ss_opts.rate_hz = 0.0;
    REQUIRE(sc.segmentation("cam/seg", caliper::TensorView::from_vector(seg, {2, 2}), ss_opts));
    wire::SceneUpdate u_seg;
    REQUIRE(viewer.wait_for<wire::SceneUpdate>(
        &u_seg, [](const wire::SceneUpdate& u) { return u.part == "image" && u.path == "cam/seg"; }));
    CHECK(u_seg.piece.find("name")->as_string() == "segmentation");

    // Clear
    REQUIRE(sc.clear("cam", true, false));
    wire::SceneClear c_msg;
    REQUIRE(viewer.wait_for<wire::SceneClear>(&c_msg, [](const wire::SceneClear& c) { return c.path == "cam"; }));
    CHECK(c_msg.recursive);

    viewer.close();
    sess.close();
}
