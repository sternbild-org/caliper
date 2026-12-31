// The viewer checks the parts of a scene, the packed values and the removal of a subtree.
#include <caliper/caliper.hpp>
#include "protocol/net/wire.h"
#include "sending_support.h"
#include "test_viewer_helper.h"

#include <doctest/doctest.h>

#include <climits>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace {

// The bytes of a resource of the shared 3.2 fixtures. Caliper Py packs them, and the tests of the native reader
// (caliper_live_tests and caliper_live_net_values_tests) restore the source arrays from them.
std::vector<uint8_t> fixture_resource(const std::string& name) {
    std::ifstream file(std::string(CALIPER_WIRE_FIXTURES_DIR) + "/v3_2/resource_scene_" + name + ".bin", std::ios::binary);
    REQUIRE(file.good());
    const std::vector<uint8_t> frame((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    wire::Message message;
    REQUIRE(wire::decode(frame.data(), frame.size(), &message).ok());
    const auto& resource = std::get<wire::Resource>(message);
    return {resource.data.data, resource.data.data + resource.data.size};
}

// A subscriber to a 3-D scene. It gives each update with the resources that came before it.
struct SceneViewer {
    Run sess;
    caliper::Scene scene;
    caliper_test::TestViewer viewer;

    SceneViewer() : scene(open(sess)) {
        REQUIRE(viewer.connect(sess.stream_url()));
        wire::Subscribe sub;
        sub.sub = 1;
        sub.view = "scene";
        sub.request_id = 1;
        REQUIRE(viewer.send(sub));
        REQUIRE(viewer.wait_for<wire::SceneClear>(nullptr, [](const wire::SceneClear& c) { return c.reset; }));
    }
    ~SceneViewer() {
        viewer.close();
        sess.close();
    }

    // The bytes of each resource of one update.
    struct Batch {
        std::map<std::string, std::vector<uint8_t>> resources;

        std::vector<uint32_t> words(const std::string& id) const {
            const std::vector<uint8_t>& bytes = resources.at(id);
            std::vector<uint32_t> out(bytes.size() / 4);
            if (!out.empty()) std::memcpy(out.data(), bytes.data(), bytes.size());
            return out;
        }
    };

    Batch next() {
        Batch out;
        for (;;) {
            caliper_test::ReceivedFrame frame;
            REQUIRE(viewer.wait_for_any(&frame));
            if (std::holds_alternative<wire::SceneUpdate>(frame.msg)) return out;
            if (const auto* r = std::get_if<wire::Resource>(&frame.msg))
                out.resources[r->resource].assign(r->data.data, r->data.data + r->data.size);
        }
    }

private:
    static caliper::Scene open(Run& sess) {
        caliper::ServeOptions opts;
        opts.port = 0;
        opts.script = "packed_scene_test";
        sess.serve(opts);
        return sess.scene("scene", true);
    }
};

}  // namespace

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
    // A points budget makes this a nondefault data view, regardless of its count.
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

TEST_CASE("an index out of range goes to the last vertex") {
    SceneViewer to;
    // The x coordinate of vertex k is 10 + k.
    const std::vector<float> positions = {10, 0, 0, 11, 0, 0, 12, 0, 0, 13, 0, 0};
    const auto vertices = caliper::TensorView::from_vector(positions, {4, 3});

    const std::vector<int32_t> edges = {-1, 1, 2, 99, INT_MIN, 0};
    caliper::SceneLinesOptions lines;
    lines.mode = CALIPER_NET_LINES_EDGES;
    lines.indices = caliper::TensorView::from_vector(edges, {3, 2});
    REQUIRE(to.scene.lines("edges", vertices, lines));
    const auto edge_batch = to.next();
    CHECK(edge_batch.words("picks") == std::vector<uint32_t>{3, 1, 2, 3, 3, 0});
    const std::vector<uint32_t> segments = edge_batch.words("segments");
    REQUIRE(segments.size() == 3 * 8);
    std::vector<float> ends;
    for (size_t i = 0; i < segments.size(); i += 4) {
        float x = 0.0f;
        std::memcpy(&x, &segments[i], sizeof(x));
        ends.push_back(x);
    }
    CHECK(ends == std::vector<float>{13, 11, 12, 13, 13, 10});

    const std::vector<int32_t> triangles = {0, -1, 1, 2, 7, INT_MIN};
    caliper::SceneMeshOptions mesh;
    mesh.indices = caliper::TensorView::from_vector(triangles, {2, 3});
    REQUIRE(to.scene.mesh("mesh", vertices, mesh));
    CHECK(to.next().words("faces") == std::vector<uint32_t>{0, 3, 1, 2, 3, 3});
}

TEST_CASE("edges without a vertex give no segment") {
    SceneViewer to;
    const std::vector<float> positions;
    const std::vector<int32_t> edges = {0, 1};
    caliper::SceneLinesOptions lines;
    lines.mode = CALIPER_NET_LINES_EDGES;
    lines.indices = caliper::TensorView::from_vector(edges, {1, 2});
    REQUIRE(to.scene.lines("edges", caliper::TensorView::from_vector(positions, {0, 3}), lines));
    const auto batch = to.next();
    CHECK(batch.words("segments").empty());
    CHECK(batch.words("picks").empty());
    CHECK(batch.words("source_indices") == std::vector<uint32_t>{0, 1});
}

TEST_CASE("a converted segmentation mask carries the width of its class IDs") {
    SceneViewer to;
    // The mask of the fixture, as i32. The packer converts it to u16.
    const std::vector<int32_t> wide = {0, 300, 65535, 7};
    REQUIRE(to.scene.segmentation("wide", caliper::TensorView::from_vector(wide, {2, 2})));
    const auto converted = to.next();
    CHECK(converted.words("info")[3] == 2);
    CHECK(converted.resources.at("info") == fixture_resource("image_segmentation_u16_bundle_info"));
    CHECK(converted.resources.at("pixels") == fixture_resource("image_segmentation_u16_bundle_pixels"));

    // A u8 mask keeps its width.
    const std::vector<uint8_t> narrow = {0, 1, 1, 2, 2, 0};
    REQUIRE(to.scene.segmentation("narrow", caliper::TensorView::from_vector(narrow, {2, 3})));
    const auto kept = to.next();
    CHECK(kept.words("info")[3] == 1);
    CHECK(kept.resources.at("info") == fixture_resource("image_segmentation_bundle_info"));
    CHECK(kept.resources.at("pixels") == fixture_resource("image_segmentation_bundle_pixels"));
}

TEST_CASE("a converted RGB image carries the channel count of its pixels") {
    SceneViewer to;
    // The colors of the fixture without their alpha. The packer converts the image to RGBA.
    std::vector<uint8_t> pixels = fixture_resource("image_color_bundle_pixels");
    REQUIRE(pixels.size() == 2 * 3 * 4);
    std::vector<uint8_t> rgb;
    for (size_t i = 0; i < pixels.size(); i += 4) {
        rgb.insert(rgb.end(), {pixels[i], pixels[i + 1], pixels[i + 2]});
        pixels[i + 3] = 255;
    }
    REQUIRE(to.scene.image("rgb", caliper::TensorView::from_vector(rgb, {2, 3, 3})));
    const auto color = to.next();
    CHECK(color.words("info")[2] == 4);
    CHECK(color.resources.at("info") == fixture_resource("image_color_bundle_info"));
    CHECK(color.resources.at("pixels") == pixels);

    // A gray image keeps its one channel, and its value repeats in red, green and blue.
    const std::vector<uint8_t> gray = {9, 200};
    REQUIRE(to.scene.image("gray", caliper::TensorView::from_vector(gray, {1, 2})));
    const auto single = to.next();
    CHECK(single.words("info")[2] == 1);
    CHECK(single.resources.at("pixels") == std::vector<uint8_t>{9, 9, 9, 255, 200, 200, 200, 255});
}
