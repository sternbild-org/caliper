// The viewer checks the parts of a scene, the packed values, the default budget and the removal of a subtree.
// A call refuses a batch above the maximum sizes, and it checks its arguments before the rate of the entity.
#include <caliper/caliper.hpp>
#include "protocol/net/wire.h"
#include "sending_support.h"
#include "test_viewer_helper.h"
#include "wire_support.h"

#include <doctest/doctest.h>

#include <array>
#include <climits>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <numeric>
#include <stdexcept>
#include <string>
#include <utility>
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

TEST_CASE("a scene call refuses a batch above a maximum and names the count and the maximum") {
    Run session;
    auto scene = session.scene("room", true);
    // Each call has an entity of its own, thus the rate of an entity skips none.
    int entities = 0;
    const auto answer = [&](const auto& call) -> std::string {
        try {
            return call("entity" + std::to_string(++entities)) ? "accepted" : "skipped";
        } catch (const std::invalid_argument& error) {
            return error.what();
        }
    };
    constexpr int64_t most_points = CALIPER_NET_MAX_BATCH_POINTS, most_items = CALIPER_NET_MAX_BATCH_ITEMS;
    const std::vector<float> zeros(size_t(most_points + 1) * 3);
    const std::vector<int32_t> ids(size_t(most_points + 1) * 3), ones(size_t(most_items + 1), 1);
    const auto rows = [&](int64_t count) { return caliper::TensorView::from_vector(zeros, {count, 3}); };
    const auto lines = [&](const char* mode, int64_t vertices, const std::vector<int32_t>& numbers,
                           std::vector<int64_t> shape) {
        return answer([&](auto path) {
            caliper::SceneLinesOptions options;
            options.mode = mode;
            (shape.size() == 1 ? options.strip_lengths : options.indices) =
                caliper::TensorView::from_vector(numbers, shape);
            return scene.lines(path, rows(vertices), options);
        });
    };
    const auto mesh = [&](int64_t vertices, int64_t triangles, int64_t side = 0) {
        return answer([&](auto path) {
            caliper::SceneMeshOptions options;
            options.indices = caliper::TensorView::from_vector(ids, {triangles, 3});
            if (side) options.uvs = caliper::TensorView::from_vector(zeros, {vertices, 2});
            if (side) options.texture = caliper::TensorView::from_vector(zeros, {side, 1, 3});
            return scene.mesh(path, rows(vertices), options);
        });
    };
    const std::vector<int32_t> whole = {int32_t(most_points + 1)}, whole_at_most = {int32_t(most_points)};

    CHECK(answer([&](auto path) { return scene.points(path, rows(most_points + 1)); }) ==
          "scene.points: 4194305 positions, more than the maximum of 4194304");
    CHECK(lines(CALIPER_NET_LINES_STRIPS, most_points + 1, whole, {1}) ==
          "scene.lines: 4194305 positions, more than the maximum of 4194304");
    CHECK(lines(CALIPER_NET_LINES_STRIPS, most_items + 1, ones, {most_items + 1}) ==
          "scene.lines: 1048577 strips, more than the maximum of 1048576");
    CHECK(lines(CALIPER_NET_LINES_EDGES, 2, ids, {most_points + 1, 2}) ==
          "scene.lines: 4194305 edges, more than the maximum of 4194304");
    CHECK(answer([&](auto path) { return scene.arrows(path, rows(most_items + 1), rows(most_items + 1)); }) ==
          "scene.arrows: 1048577 origins, more than the maximum of 1048576");
    CHECK(answer([&](auto path) { return scene.boxes(path, rows(most_items + 1), rows(most_items + 1)); }) ==
          "scene.boxes: 1048577 centers, more than the maximum of 1048576");
    CHECK(mesh(most_points + 1, 1) == "scene.mesh: 4194305 positions, more than the maximum of 4194304");
    CHECK(mesh(3, most_points + 1) == "scene.mesh: 4194305 triangles, more than the maximum of 4194304");

    const auto labels = [&](size_t count, bool points) {
        return answer([&](auto path) {
            const auto at = rows(int64_t(count));
            const std::vector<std::string> names(count, "name");
            if (points) {
                caliper::ScenePointsOptions options;
                options.labels = names;
                return scene.points(path, at, options);
            } else {
                caliper::SceneBoxesOptions options;
                options.labels = names;
                return scene.boxes(path, at, at, options);
            }
        });
    };
    CHECK(labels(4097, true) == "scene.points: 4097 labels, more than the maximum of 4096");
    CHECK(labels(4097, false) == "scene.boxes: 4097 labels, more than the maximum of 4096");
    CHECK(labels(CALIPER_NET_MAX_LABELS, true) == "accepted");

    const auto pixels = [&](int64_t height, int64_t width) {
        return caliper::TensorView::from_vector(zeros, {height, width});
    };
    const int64_t side = CALIPER_NET_MAX_IMAGE_SIDE;
    const auto camera = [&](int64_t width, int64_t height) {
        return answer([&](auto path) {
            caliper::SceneCameraOptions options;
            options.fx = options.fy = 1.0;
            options.width = int(width), options.height = int(height);
            return scene.camera(path, options);
        });
    };
    CHECK(answer([&](auto path) { return scene.image(path, pixels(side + 1, 1)); }) ==
          "scene.image: 8193 pixels on a side, more than the maximum of 8192");
    CHECK(answer([&](auto path) { return scene.depth(path, pixels(1, side + 1)); }) ==
          "scene.depth: 8193 pixels on a side, more than the maximum of 8192");
    CHECK(answer([&](auto path) { return scene.segmentation(path, pixels(side + 1, 1)); }) ==
          "scene.segmentation: 8193 pixels on a side, more than the maximum of 8192");
    CHECK(mesh(3, 1, side + 1) == "scene.mesh: 8193 pixels on a side, more than the maximum of 8192");
    CHECK(camera(1, side + 1) == "scene.camera: 8193 pixels on a side, more than the maximum of 8192");
    CHECK(answer([&](auto path) { return scene.image(path, pixels(1, side)); }) == "accepted");
    CHECK(camera(side, side) == "accepted");

    // The largest batches still fit their resources.
    CHECK(answer([&](auto path) { return scene.points(path, rows(most_points)); }) == "accepted");
    CHECK(lines(CALIPER_NET_LINES_STRIPS, most_points, whole_at_most, {1}) == "accepted");
    CHECK(answer([&](auto path) { return scene.boxes(path, rows(most_items), rows(most_items)); }) == "accepted");
}

namespace {

// A correct call and a wrong call of one method, for an entity path.
struct SceneCalls {
    const char* what;
    std::function<bool(const std::string&)> right, wrong;
};

caliper::TensorView zero_array(std::vector<int64_t> shape) {
    static const std::vector<float> zeros(48);
    return caliper::TensorView::from_vector(zeros, std::move(shape));
}

// Each second batch of an entity part is above the rate of this scene.
caliper::Scene slow_scene(Run& session) {
    caliper::SceneOptions options;
    options.rate_hz = std::numeric_limits<double>::min();
    return session.scene("slow", options);
}

std::vector<SceneCalls> scene_calls(caliper::Scene scene) {
    using Shape = std::vector<int64_t>;
    const auto points = [=](caliper::TensorView positions, Shape values, const char* cmap) {
        return [=](const std::string& path) mutable {
            caliper::ScenePointsOptions options;
            options.values = zero_array(values);
            options.cmap = cmap;
            return scene.points(path, positions, options);
        };
    };
    const auto lines = [=](const char* mode, int64_t vertices) {
        return [=](const std::string& path) mutable {
            caliper::SceneLinesOptions options;
            options.mode = mode;
            return scene.lines(path, zero_array({vertices, 3}), options);
        };
    };
    const auto arrows = [=](bool colors) {
        return [=](const std::string& path) mutable {
            caliper::SceneArrowsOptions options;
            options.values = zero_array({4});
            if (colors) options.colors = zero_array({4, 3});
            return scene.arrows(path, zero_array({4, 3}), zero_array({4, 3}), options);
        };
    };
    const auto boxes = [=](Shape rotations) {
        return [=](const std::string& path) mutable {
            caliper::SceneBoxesOptions options;
            options.rotations = zero_array(rotations);
            return scene.boxes(path, zero_array({4, 3}), zero_array({4, 3}), options);
        };
    };
    const auto mesh = [=](Shape texture) {
        return [=](const std::string& path) mutable {
            caliper::SceneMeshOptions options;
            options.uvs = zero_array({3, 2});
            options.texture = zero_array(texture);
            return scene.mesh(path, zero_array({3, 3}), options);
        };
    };
    const auto image = [=](Shape shape) {
        return [=](const std::string& path) mutable { return scene.image(path, zero_array(shape)); };
    };
    const auto depth = [=](const char* cmap) {
        return [=](const std::string& path) mutable {
            caliper::SceneDepthOptions options;
            options.cmap = cmap;
            return scene.depth(path, zero_array({2, 2}), options);
        };
    };
    const auto segmentation = [=](Shape shape) {
        return [=](const std::string& path) mutable { return scene.segmentation(path, zero_array(shape)); };
    };
    const auto cloud = zero_array({4, 3});
    auto no_data = cloud, strides = cloud;
    no_data.data = nullptr;
    strides.strides = {3};
    return {
        {"positions of a wrong shape", points(cloud, {4}, "viridis"), points(zero_array({4, 2}), {4}, "viridis")},
        {"positions without data", points(cloud, {4}, "viridis"), points(no_data, {4}, "viridis")},
        {"positions with wrong strides", points(cloud, {4}, "viridis"), points(strides, {4}, "viridis")},
        {"a wrong count of values", points(cloud, {4}, "viridis"), points(cloud, {3}, "viridis")},
        {"an unknown colormap", points(cloud, {4}, "viridis"), points(cloud, {4}, "no such map")},
        {"an odd count of vertices", lines(CALIPER_NET_LINES_SEGMENTS, 4), lines(CALIPER_NET_LINES_SEGMENTS, 3)},
        {"edges without indices", lines(CALIPER_NET_LINES_SEGMENTS, 4), lines(CALIPER_NET_LINES_EDGES, 4)},
        {"strips without lengths", lines(CALIPER_NET_LINES_SEGMENTS, 4), lines(CALIPER_NET_LINES_STRIPS, 4)},
        {"arrows with colors and values", arrows(false), arrows(true)},
        {"rotations of a wrong shape", boxes({4, 4}), boxes({4, 3})},
        {"a texture of a wrong shape", mesh({2, 2, 3}), mesh({2, 2, 2})},
        {"an image of a wrong shape", image({2, 2, 3}), image({2, 2, 2})},
        {"a depth image with an unknown colormap", depth("viridis"), depth("no such map")},
        {"a segmentation of a wrong shape", segmentation({2, 2}), segmentation({2, 2, 3})},
    };
}

}  // namespace

TEST_CASE("a refused scene call does not use the interval of its entity") {
    Run session;
    auto scene = slow_scene(session);
    int entities = 0;
    for (const SceneCalls& calls : scene_calls(scene)) {
        CAPTURE(calls.what);
        const std::string path = "entity" + std::to_string(++entities);
        CHECK_THROWS_AS(calls.wrong(path), std::invalid_argument);
        CHECK(calls.right(path));
        CHECK_FALSE(calls.right(path));
    }
}

TEST_CASE("a wrong scene call throws within the interval of its entity") {
    Run session;
    auto scene = slow_scene(session);
    int entities = 0;
    for (const SceneCalls& calls : scene_calls(scene)) {
        CAPTURE(calls.what);
        const std::string path = "entity" + std::to_string(++entities);
        CHECK(calls.right(path));
        CHECK_THROWS_AS(calls.wrong(path), std::invalid_argument);
    }
}

TEST_CASE("a scene call that the rate drops reads no tensor") {
    Run session;
    auto scene = slow_scene(session);
    int reads = 0;
    const auto on_device = [&](caliper::TensorView host, std::function<void()> before = {}) {
        caliper::TensorView device = host;
        device.data = nullptr;
        device.device = caliper::Device::cuda();
        device.to_cpu = [&reads, host, before] {
            if (before) before();
            ++reads;
            return host;
        };
        return device;
    };
    const auto cloud = zero_array({4, 3});
    CHECK(scene.points("cloud", on_device(cloud)));
    CHECK(reads == 1);
    CHECK_FALSE(scene.points("cloud", on_device(cloud)));
    CHECK(reads == 1);

    // The sum of the strip lengths is known only after the read. A refusal there leaves the interval free too.
    const auto strips = [&](const std::vector<int32_t>& lengths) {
        caliper::SceneLinesOptions options;
        options.mode = CALIPER_NET_LINES_STRIPS;
        options.strip_lengths = on_device(caliper::TensorView::from_vector(lengths));
        return scene.lines("path", cloud, options);
    };
    const std::vector<int32_t> right = {2, 2}, wrong = {2, 1};
    CHECK_THROWS_AS(strips(wrong), std::invalid_argument);
    CHECK(strips(right));
    CHECK(reads == 3);
    CHECK_FALSE(strips(wrong));
    CHECK(reads == 3);

    // Another call logs the entity while this call reads its tensor.
    CHECK_FALSE(scene.points("shared", on_device(cloud, [&] { CHECK(scene.points("shared", cloud)); })));
}

TEST_CASE("a static batch does not use the interval of the live batches of its entity") {
    Run session;
    auto scene = slow_scene(session);
    const auto points = [&](bool is_static) {
        caliper::ScenePointsOptions options;
        options.is_static = is_static;
        return scene.points("cloud", zero_array({4, 3}), options);
    };
    CHECK(points(true));
    CHECK(points(false));
    CHECK_FALSE(points(false));
    CHECK(points(true));
    CHECK_FALSE(points(false));
}

TEST_CASE("a scene refuses an entity or a batch above its maximum") {
    Run session;
    caliper::SceneOptions options;
    options.rate_hz = 0.0;
    auto scene = session.scene("room", options);
    const auto row = zero_array({1, 3});
    const auto points = [&](const std::string& path) { return scene.points(path, row); };
    const auto refusal = [](const auto& call) -> std::string {
        try {
            return call() ? "accepted" : "skipped";
        } catch (const std::invalid_argument& error) {
            return error.what();
        }
    };

    SUBCASE("The root and each ancestor of a path count as entities") {
        const std::array<float, 16> matrix{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        CHECK(points(""));
        CHECK(points("arm/hand/finger"));
        CHECK(scene.transform("tool", matrix));
        // The root, three entities of the arm and the tool.
        for (int i = 5; i < CALIPER_NET_MAX_ENTITIES - 1; ++i) CHECK(points("e" + std::to_string(i)));
        CHECK(refusal([&] { return points("rig/left"); }) ==
              "scene.points: 1025 entities with the root and each ancestor, more than the maximum of 1024");
        CHECK(points("last"));
        const char* above = ": 1025 entities with the root and each ancestor, more than the maximum of 1024";
        CHECK(refusal([&] { return points("arm/hand/thumb"); }) == std::string("scene.points") + above);
        CHECK(refusal([&] { return scene.transform("new", matrix); }) == std::string("scene.transform") + above);
        CHECK(points("last"));
        CHECK(scene.arrows("arm/hand", row, row));
        CHECK(scene.transform("arm", matrix));
        // The app keeps the entities of a clear, thus the producer counts them too.
        CHECK(scene.clear("", /*recursive=*/true, /*is_static=*/true));
        CHECK(refusal([&] { return points("new"); }) == std::string("scene.points") + above);
        CHECK(points("e5"));
    }
    SUBCASE("A clear gives the room of its batches back") {
        for (int i = 0; i < CALIPER_NET_MAX_BATCHES / 2; ++i) {
            const std::string path = i ? "e" + std::to_string(i) : "";
            CHECK(points(path));
            CHECK(scene.arrows(path, row, row));
        }
        const auto boxes = [&] { return scene.boxes("e1", row, row); };
        CHECK(refusal(boxes) == "scene.boxes: 2049 batches, more than the maximum of 2048");
        CHECK(points("e1"));
        caliper::ScenePointsOptions fixed;
        fixed.is_static = true;
        CHECK(scene.points("e2", row, fixed));
        CHECK(scene.clear("e2"));
        CHECK(boxes());
        CHECK(refusal([&] { return scene.boxes("e2", row, row); }) ==
              "scene.boxes: 2049 batches, more than the maximum of 2048");
    }
}

// The bytes of each resource that the viewer gets until the next update of the scene.
std::map<std::string, std::vector<uint8_t>> next_batch(caliper_test::TestViewer& viewer, wire::SceneUpdate& update) {
    std::map<std::string, std::vector<uint8_t>> resources;
    for (;;) {
        caliper_test::ReceivedFrame frame;
        REQUIRE(viewer.wait_for_any(&frame));
        if (const auto* r = std::get_if<wire::Resource>(&frame.msg))
            resources[r->resource].assign(r->data.data, r->data.data + r->data.size);
        if (const auto* u = std::get_if<wire::SceneUpdate>(&frame.msg)) {
            update = *u;
            return resources;
        }
    }
}

TEST_CASE("each segment of a strip has the value of its strip") {
    Run session;
    caliper::ServeOptions options;
    options.port = 0;
    options.script = "scene_strip_test";
    session.serve(options);
    auto scene = session.scene("room", true);
    const std::vector<int32_t> lengths = {2, 1, 3};
    const std::vector<float> values = {10.0f, 20.0f, 30.0f};
    caliper::SceneLinesOptions lines;
    lines.mode = CALIPER_NET_LINES_STRIPS;
    lines.color_per = CALIPER_NET_COLOR_PER_STRIP;
    lines.strip_lengths = caliper::TensorView::from_vector(lengths);
    lines.values = caliper::TensorView::from_vector(values);
    REQUIRE(scene.lines("path", zero_array({6, 3}), lines));

    caliper_test::TestViewer viewer;
    REQUIRE(viewer.connect(session.stream_url()));
    wire::Subscribe subscribe;
    subscribe.sub = subscribe.request_id = 1;
    subscribe.view = "room";
    REQUIRE(viewer.send(subscribe));
    wire::SceneUpdate update;
    auto resources = next_batch(viewer, update);
    // One segment starts at each vertex but the last. The value of its strip is in the words 3 and 7.
    std::vector<float> words(resources["segments"].size() / sizeof(float));
    REQUIRE(words.size() == 5 * 8);
    std::memcpy(words.data(), resources["segments"].data(), resources["segments"].size());
    std::vector<float> starts, ends;
    for (size_t segment = 0; segment < 5; ++segment) {
        starts.push_back(words[segment * 8 + 3]);
        ends.push_back(words[segment * 8 + 7]);
    }
    CHECK(starts == std::vector<float>{10.0f, 10.0f, 20.0f, 30.0f, 30.0f});
    CHECK(ends == starts);
}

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

            wire::SceneUpdate update;
            auto resources = next_batch(viewer, update);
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
