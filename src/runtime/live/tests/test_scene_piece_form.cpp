// The piece form of the scene batches (runtime/live/scene_piece_form.h) against the golden frames.
#include "protocol/net/wire.h"
#include "runtime/live/scene_piece_form.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace wire = caliper_net::wire;

// The piece form of SCENE_UPDATE on the receiving side: a scene program's RESOURCE waits in the inbox
// for the update that names it with the same count; another program's goes past; a missing or
// mismatched version drops the update; the arrays come back from points@1's and image@1's bytes.
TEST_CASE("live/net: the piece form's inbox pairs a scene program's versions with its update") {
    namespace wire = caliper_net::wire;
    caliper_live::ScenePieceInbox inbox;
    auto resource = [](const std::string& program, const std::string& id, uint32_t count, uint32_t stride) {
        wire::Resource r;
        r.program = program;
        r.resource = id;
        r.count = count;
        r.stride = stride;
        return r;
    };
    // Three points (0, 1, 2), (3, 4, 5), (6, 7, 8) with radius 0.5 and values 10, 11, 12.
    auto bytes = std::make_shared<std::vector<uint8_t>>(3 * 32, 0);
    for (uint32_t i = 0; i < 3; ++i) {
        const float p[4] = {float(3 * i), float(3 * i + 1), float(3 * i + 2), 0.5f};
        const float v = 10.0f + float(i);
        std::memcpy(bytes->data() + i * 32, p, 16);
        std::memcpy(bytes->data() + i * 32 + 16, &v, 4);
        std::memcpy(bytes->data() + i * 32 + 20, &i, 4);
    }
    CHECK_FALSE(inbox.take(resource("bars", "points", 3, 32), bytes));
    CHECK(inbox.held() == 0);
    CHECK(inbox.take(resource("scene.7", "points", 3, 32), bytes));
    wire::SceneUpdate u;
    u.part = CALIPER_NET_PART_POINTS;
    u.program = std::string("scene.7");
    u.piece = caliper_net::Json::object();
    u.piece.set("name", "points");
    u.piece.set("version", 1);
    u.resources = caliper_net::Json::object();
    u.resources.set("points", caliper_net::Json(uint64_t(4)));
    u.names = {"positions", "values", "radii"};
    std::string why;
    CHECK_FALSE(inbox.pair(u, nullptr, &why));   // another count
    CHECK(why.find("another count") != std::string::npos);
    u.resources.set("points", caliper_net::Json(uint64_t(3)));
    std::shared_ptr<const void> owner = inbox.pair(u, nullptr, &why);
    REQUIRE(owner);
    CHECK(inbox.held() == 0);
    REQUIRE(u.paired.size() == 1);
    CHECK(u.paired[0].shape == std::vector<int64_t>{3, 32});
    std::vector<wire::Section> arrays;
    std::vector<std::vector<uint8_t>> owned;
    REQUIRE_MESSAGE(caliper_live::scene_piece_arrays(u, 2, &arrays, &owned, &why), why);
    REQUIRE(arrays.size() == 3);
    CHECK(arrays[0].name == "positions");
    CHECK(arrays[0].shape == std::vector<int64_t>{3, 2});
    const float* pos = reinterpret_cast<const float*>(arrays[0].data);
    CHECK(pos[0] == 0.0f);
    CHECK(pos[1] == 1.0f);
    CHECK(pos[2] == 3.0f);
    CHECK(pos[5] == 7.0f);
    CHECK(reinterpret_cast<const float*>(arrays[1].data)[2] == 12.0f);
    CHECK(reinterpret_cast<const float*>(arrays[2].data)[1] == 0.5f);
    wire::SceneUpdate again = u;
    again.paired.clear();
    CHECK_FALSE(inbox.pair(again, nullptr, &why));   // its version went with the first update
    CHECK(why.find("did not arrive") != std::string::npos);
    // A grey image of 2 x 3 pixels: image@1's pixels repeat the value; info holds 3, 2 and 1 channel.
    auto px = std::make_shared<std::vector<uint8_t>>(6 * 4, 0);
    for (uint32_t i = 0; i < 6; ++i) {
        const uint32_t g = 40 * i, rgba = 0xff000000u | g | (g << 8) | (g << 16);
        std::memcpy(px->data() + i * 4, &rgba, 4);
    }
    auto info = std::make_shared<std::vector<uint8_t>>(80, 0);
    const uint32_t size[4] = {3, 2, 1, 0};
    std::memcpy(info->data(), size, 16);
    // The pixels travel as an rgba8unorm texture of the image's size.
    wire::Resource texels = resource("scene.8", "pixels", 6, 4);
    texels.width = 3;
    texels.height = 2;
    CHECK(inbox.take(texels, px));
    CHECK(inbox.take(resource("scene.8", "info", 1, 80), info));
    wire::SceneUpdate im;
    im.part = CALIPER_NET_PART_IMAGE;
    im.program = std::string("scene.8");
    im.piece = caliper_net::Json::object();
    im.piece.set("name", "image");
    im.piece.set("version", 1);
    im.resources = caliper_net::Json::object();
    im.resources.set("pixels", caliper_net::Json(uint64_t(6)));
    im.resources.set("info", caliper_net::Json(uint64_t(1)));
    im.names = {"pixels"};
    REQUIRE(inbox.pair(im, nullptr, &why));
    REQUIRE(im.paired.size() == 2);
    CHECK(im.paired[0].shape == std::vector<int64_t>{2, 3, 4});   // the texture's rows of texels
    arrays.clear();
    owned.clear();
    REQUIRE_MESSAGE(caliper_live::scene_piece_arrays(im, 0, &arrays, &owned, &why), why);
    REQUIRE(arrays.size() == 1);
    CHECK(arrays[0].shape == std::vector<int64_t>{2, 3});
    CHECK(arrays[0].data[5] == 200);
    // A piece of another version is not read.
    im.piece.set("version", 2);
    CHECK_FALSE(caliper_live::scene_piece_arrays(im, 0, &arrays, &owned, &why));
    // Pixels sent as a buffer, without the texture's size, are of another layout.
    im.piece.set("version", 1);
    CHECK(inbox.take(resource("scene.8", "pixels", 6, 4), px));
    CHECK(inbox.take(resource("scene.8", "info", 1, 80), info));
    im.paired.clear();
    REQUIRE(inbox.pair(im, nullptr, &why));
    CHECK_FALSE(caliper_live::scene_piece_arrays(im, 0, &arrays, &owned, &why));
    CHECK(why.find("another layout") != std::string::npos);
}

TEST_CASE("live/net: every scene piece restores its source arrays and rejects malformed resources") {
    namespace wire = caliper_net::wire;
    for (const char* suffix : {"lines_segments", "lines_strip", "lines_strips", "lines_edges", "lines_unused",
                              "lines_singletons", "arrows", "boxes", "boxes_2d", "mesh", "mesh_normals",
                              "mesh_textured", "mesh_colors", "image_depth", "image_depth_f32",
                              "image_segmentation", "image_segmentation_u16"}) {
        CAPTURE(suffix);
        std::vector<std::vector<uint8_t>> frames;
        auto load = [&](const std::string& name) {
            std::ifstream in(std::string(CALIPER_TEST_SOURCE_ROOT) + "/tests/support/fixtures/wire_v3/v3_2/" + name + ".bin",
                             std::ios::binary);
            REQUIRE(in.good());
            frames.emplace_back(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            wire::Message out;
            REQUIRE(wire::decode(frames.back().data(), frames.back().size(), &out).ok());
            return out;
        };
        auto source_message = load(std::string("scene_update_") + suffix);
        auto piece_message = load(std::string("scene_update_") + suffix + "_bundle");
        const auto& source = std::get<wire::SceneUpdate>(source_message);
        auto& piece = std::get<wire::SceneUpdate>(piece_message);
        caliper_live::ScenePieceInbox inbox;
        for (const auto& resource : piece.resources.members()) {
            const auto message = load(std::string("resource_scene_") + suffix + "_bundle_" + resource.first);
            const auto& r = std::get<wire::Resource>(message);
            REQUIRE(inbox.take(r, std::make_shared<const std::vector<uint8_t>>(r.data.data, r.data.data + r.data.size)));
        }
        std::string why;
        auto owner = inbox.pair(piece, nullptr, &why);
        REQUIRE_MESSAGE(owner, why);
        std::vector<wire::Section> arrays;
        std::vector<std::vector<uint8_t>> owned;
        const uint32_t dims = source.part == "image" ? 3u : uint32_t(source.arrays[0].shape[1]);
        REQUIRE_MESSAGE(caliper_live::scene_piece_arrays(piece, dims, &arrays, &owned, &why), why);
        REQUIRE(arrays.size() == source.arrays.size());
        for (const auto& before : source.arrays) {
            const auto after = std::find_if(arrays.begin(), arrays.end(), [&](const auto& a) { return a.name == before.name; });
            REQUIRE(after != arrays.end());
            CHECK(before.shape == after->shape);
            if (piece.piece.find("name")->as_string() == "depth") {
                CHECK(after->dtype == CALIPER_NET_DTYPE_F32);
                const size_t n = size_t(before.shape[0] * before.shape[1]);
                REQUIRE(after->size == n * 4);
                const auto* scale_key = source.params.find("scale");
                const float scale = scale_key ? float(scale_key->as_double()) : before.dtype == CALIPER_NET_DTYPE_U16 ? .001f : 1.f;
                for (size_t i = 0; i < n; ++i) {
                    float raw;
                    if (before.dtype == CALIPER_NET_DTYPE_U16) { uint16_t v; std::memcpy(&v, before.data + i * 2, 2); raw = float(v); }
                    else std::memcpy(&raw, before.data + i * 4, 4);
                    float depth; std::memcpy(&depth, after->data + i * 4, 4);
                    CHECK(depth == raw * scale);
                }
            } else {
                CHECK(before.dtype == after->dtype);
                REQUIRE(before.size == after->size);
                CHECK(std::memcmp(before.data, after->data, before.size) == 0);
            }
        }
        // A forbidden optional column must fail before it can address bytes past a compact row.
        if (piece.part == "mesh" || piece.part == "arrows") {
            auto malformed = piece;
            malformed.names.push_back("rotations");
            arrays.clear(); owned.clear();
            CHECK_FALSE(caliper_live::scene_piece_arrays(malformed, dims, &arrays, &owned, &why));
            CHECK(owned.empty());
        }
        // The first drawing buffer is mandatory and its stride must match the library layout.
        const std::string name = piece.piece.find("name")->as_string();
        const std::string buffer = name == "lines" ? "segments" : name == "mesh" ? "vertices" :
                                   name == "depth" || name == "segmentation" ? "pixels" : name;
        for (auto& r : piece.paired) if (r.name == buffer) r.shape.back() += 4;
        arrays.clear(); owned.clear();
        CHECK_FALSE(caliper_live::scene_piece_arrays(piece, dims, &arrays, &owned, &why));
        CHECK_FALSE(why.empty());
    }
}
