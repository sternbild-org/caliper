// The viewer checks the parts of a scene and the removal of a subtree.
#include <caliper/caliper.hpp>
#include "protocol/net/wire.h"
#include "sending_support.h"
#include "test_viewer_helper.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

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

TEST_CASE("a subscription to a scene takes only the default data view") {
    Run session;
    caliper::ServeOptions options;
    options.port = 0;
    options.script = "scene_data_view_test";
    session.serve(options);
    auto scene = session.scene("world", true);
    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(session.stream_url()));

    uint32_t id = 0;
    const auto reply_to = [&](auto message, uint32_t sub, const Json& data_view) {
        message.request_id = ++id;
        message.sub = sub;
        message.view = "world";
        message.data_view = data_view;
        REQUIRE(viewer.send(message));
        wire::ViewReply reply;
        REQUIRE(viewer.wait_for<wire::ViewReply>(&reply, [&](const wire::ViewReply& r) { return r.request_id == id; }));
        return reply;
    };
    const auto code = [](const wire::ViewReply& reply) {
        return reply.error.is_object() ? reply.error.find("code")->as_string() : std::string();
    };
    const Json standard = wire::scene_data_view();
    Json budget = Json::object();
    budget.set("max_points", int64_t(5));
    Json other = Json::object();
    other.set("budget", budget);

    CHECK(reply_to(wire::Subscribe{}, 1, Json()).data_view == standard);
    CHECK(reply_to(wire::Subscribe{}, 2, Json::object()).data_view == standard);
    CHECK(reply_to(wire::Subscribe{}, 3, standard).data_view == standard);
    CHECK(code(reply_to(wire::Subscribe{}, 4, other)) == CALIPER_NET_ERR_BAD_DATA_VIEW);

    CHECK(reply_to(wire::ViewRequest{}, 1, standard).data_view == standard);
    CHECK(code(reply_to(wire::ViewRequest{}, 1, other)) == CALIPER_NET_ERR_BAD_DATA_VIEW);
    CHECK(code(reply_to(wire::ViewRequest{}, 4, Json::object())) == CALIPER_NET_ERR_UNKNOWN_SUBSCRIPTION);
}
