// Check the lifetime and order of a scene batch across the thread handoff, the pixels of an image piece and the batch limits.
#include "caliper/live_net.h"
#include "protocol/net/wire.h"
#include "runtime/live/live_net_scene_inbox.h"
#include "runtime/live/scene_piece_form.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <variant>
#include <vector>

using caliper_live::NetSceneInbox;
using caliper_live::SceneQueue;
using caliper_net::Json;
using caliper_net::wire::SceneClear;
using caliper_net::wire::Section;

TEST_CASE("a scene batch retains its frame until the consumer releases it") {
    NetSceneInbox inbox;
    std::weak_ptr<const void> frame;
    {
        auto bytes = std::make_shared<int>(1);
        frame = bytes;
        CHECK_FALSE(inbox.push(bytes, SceneClear{}, "unused section"));
    }
    {
        SceneQueue::Batch batch;
        REQUIRE(inbox.take(&batch));
        REQUIRE(batch.items.size() == 2);
        CHECK(std::get<std::string>(batch.items.front().msg) == "unused section");
        CHECK(std::holds_alternative<SceneClear>(batch.items.back().msg));
        CHECK_FALSE(frame.expired());
        CHECK_FALSE(inbox.take(&batch));
        CHECK(batch.items.size() == 2);
    }
    CHECK(frame.expired());
}

TEST_CASE("a scene reset replaces queued messages but cannot restart a stopped view") {
    NetSceneInbox inbox;
    SceneClear reset;
    reset.reset = true;
    inbox.note("older message");
    inbox.push({}, reset, {});
    SceneQueue::Batch batch;
    REQUIRE(inbox.take(&batch));
    REQUIRE(batch.items.size() == 1);
    CHECK(std::get<SceneClear>(batch.items.front().msg).reset);
    inbox.note("pending message");
    inbox.stop();
    inbox.push({}, reset, {});
    CHECK_FALSE(inbox.take(&batch));
}

TEST_CASE("the native reader restores the pixels of a color image piece") {
    namespace wire = caliper_net::wire;
    std::vector<std::vector<uint8_t>> frames;
    auto load = [&](const std::string& name) {
        std::ifstream file(CALIPER_TEST_SOURCE_ROOT "/tests/support/fixtures/wire_v3/v3_2/" + name + ".bin",
                           std::ios::binary);
        REQUIRE(file.good());
        frames.emplace_back(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        wire::Message message;
        REQUIRE(wire::decode(frames.back().data(), frames.back().size(), &message).ok());
        return message;
    };
    caliper_live::ScenePieceInbox inbox;
    for (const char* id : {"pixels", "info"}) {
        const wire::Message message = load(std::string("resource_scene_image_color_bundle_") + id);
        const auto& r = std::get<wire::Resource>(message);
        REQUIRE(inbox.take(r, std::make_shared<const std::vector<uint8_t>>(r.data.data, r.data.data + r.data.size)));
    }
    wire::Message piece = load("scene_update_image_color_bundle");
    auto& update = std::get<wire::SceneUpdate>(piece);
    std::string why;
    const auto keep = inbox.pair(update, nullptr, &why);
    REQUIRE_MESSAGE(keep, why);
    std::vector<wire::Section> arrays;
    std::vector<std::vector<uint8_t>> owned;
    REQUIRE_MESSAGE(caliper_live::scene_piece_arrays(update, 3, &arrays, &owned, &why), why);

    const wire::Message source = load("scene_update_image_color");
    const wire::Section* sent = std::get<wire::SceneUpdate>(source).array("pixels");
    REQUIRE(sent);
    REQUIRE(arrays.size() == 1);
    CHECK(arrays[0].dtype == sent->dtype);
    CHECK(arrays[0].shape == sent->shape);
    CHECK(std::vector<uint8_t>(arrays[0].data, arrays[0].data + arrays[0].size) ==
          std::vector<uint8_t>(sent->data, sent->data + sent->size));
}

TEST_CASE("a line batch in the piece form has at most the maximum number of strips") {
    // Caliper Net 3.2 sets one batch item per strip and gives the row sizes for lines@1.
    constexpr int64_t most = CALIPER_NET_MAX_BATCH_ITEMS;
    // Each strip has one vertex, and one segment row joins each vertex to the next one.
    const std::vector<int32_t> lengths(size_t(most) + 1, 1);
    const std::vector<uint8_t> zeros(size_t(most) * 32);
    std::string why;
    const auto accepts = [&](int64_t strips) {
        caliper_net::wire::SceneUpdate update;
        update.part = "lines";
        update.piece = Json::object();
        update.piece.set("name", "lines");
        update.piece.set("version", int64_t(1));
        update.params = Json::object();
        update.params.set("mode", CALIPER_NET_LINES_STRIPS);
        update.names = {"positions", "strip_lengths"};
        const auto resource = [&](const char* name, int64_t rows, int64_t stride, const void* data) {
            update.paired.push_back(
                Section::make(name, CALIPER_NET_DTYPE_U8, {rows, stride}, data, size_t(rows * stride)));
        };
        resource("segments", strips - 1, 32, zeros.data());
        resource("info", 1, 12, zeros.data());
        resource("picks", strips - 1, 8, zeros.data());
        resource("source_positions", strips, 8, zeros.data());
        resource("source_strip_lengths", strips, 4, lengths.data());
        std::vector<Section> arrays;
        std::vector<std::vector<uint8_t>> owned;
        return caliper_live::scene_piece_arrays(update, 2, &arrays, &owned, &why);
    };
    CHECK_MESSAGE(accepts(most), why);
    REQUIRE_FALSE(accepts(most + 1));
    CHECK(why == "the resource source_strip_lengths has " + std::to_string(most + 1) +
                 " rows, more than the maximum of " + std::to_string(most));
}

TEST_CASE("a scene piece reports the first failed check") {
    caliper_net::wire::SceneUpdate update;
    update.piece = Json::object();
    update.piece.set("version", int64_t(1));
    update.names = {"positions"};
    // Caliper Net 3.2 bounds points and segments by the vertex count. No check here reads a row.
    const int64_t rows = int64_t(CALIPER_NET_MAX_BATCH_POINTS) + 1;
    const uint8_t first = 0;
    const auto resource = [&](const char* name, int64_t count, int64_t stride) {
        update.paired.push_back(
            Section::make(name, CALIPER_NET_DTYPE_U8, {count, stride}, &first, size_t(count * stride)));
    };
    const auto refusal = [&](uint32_t dims) {
        std::vector<Section> arrays;
        std::vector<std::vector<uint8_t>> owned;
        std::string why;
        CHECK_FALSE(caliper_live::scene_piece_arrays(update, dims, &arrays, &owned, &why));
        return why;
    };

    SUBCASE("excess points with four dimensions") {
        update.part = "points";
        update.piece.set("name", "points");
        resource("points", rows, caliper_live::kScenePointStride);
        CHECK(refusal(3) == "points@1's resource points of another layout");
        CHECK(refusal(4) == "points@1's resource points of another layout");
        update.paired.front().size = 0;
        CHECK(refusal(4) == "points@1's resource points of another layout");
    }
    SUBCASE("excess segments and two info rows") {
        update.part = "lines";
        update.piece.set("name", "lines");
        resource("segments", rows, 32);
        resource("info", 2, 12);
        SUBCASE("missing picks") {
            CHECK(refusal(3) == "lines@1 resources have another layout");
        }
        SUBCASE("excess picks") {
            resource("picks", rows, 8);
            CHECK(refusal(3) == "lines@1 resources have another layout");
        }
    }
}
