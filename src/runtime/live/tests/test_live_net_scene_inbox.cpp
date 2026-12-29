// Check the lifetime and order of a scene batch across the thread handoff, and the pixels of an image piece.
#include "protocol/net/wire.h"
#include "runtime/live/live_net_scene_inbox.h"
#include "runtime/live/scene_piece_form.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <variant>
#include <vector>

using caliper_live::NetSceneInbox;
using caliper_live::SceneQueue;
using caliper_net::wire::SceneClear;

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
