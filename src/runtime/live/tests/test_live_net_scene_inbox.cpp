// Check the lifetime and order of a scene batch across the thread handoff, and the largest batch in the piece form.
#include "caliper/live_net.h"
#include "runtime/live/live_net_scene_inbox.h"
#include "runtime/live/scene_piece_form.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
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

using caliper_net::Json;
using caliper_net::wire::Section;

TEST_CASE("a line batch in the piece form has at most the maximum number of strips") {
    constexpr int64_t most = CALIPER_NET_MAX_BATCH_ITEMS;
    // Each strip has one vertex, and one segment row joins each vertex to the next one.
    const std::vector<int32_t> lengths(size_t(most) + 1, 1);
    const std::vector<uint8_t> zeros(size_t(most) * 32);
    const auto strips_of = [&](int64_t strips) {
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
        std::string why;
        const bool accepted = caliper_live::scene_piece_arrays(update, 2, &arrays, &owned, &why);
        return accepted ? "accepted" : why;
    };
    CHECK(strips_of(most) == "accepted");
    CHECK(strips_of(most + 1) == "the resource source_strip_lengths has 1048577 rows, more than the maximum of 1048576");
}

TEST_CASE("a point batch in the piece form above the maximum is refused with its count") {
    caliper_net::wire::SceneUpdate update;
    update.part = "points";
    update.piece = Json::object();
    update.piece.set("name", "points");
    update.piece.set("version", int64_t(1));
    update.names = {"positions"};
    // The app compares the count before it reads a row, thus the resource has no bytes behind it.
    const int64_t rows = int64_t(CALIPER_NET_MAX_BATCH_POINTS) + 1;
    const uint8_t first = 0;
    update.paired.push_back(Section::make("points", CALIPER_NET_DTYPE_U8, {rows, 32}, &first, size_t(rows) * 32));
    std::vector<Section> arrays;
    std::vector<std::vector<uint8_t>> owned;
    std::string why;
    CHECK_FALSE(caliper_live::scene_piece_arrays(update, 3, &arrays, &owned, &why));
    CHECK(why == "the resource points has 4194305 rows, more than the maximum of 4194304");
}
