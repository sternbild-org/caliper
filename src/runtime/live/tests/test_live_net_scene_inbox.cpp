// Check the lifetime and order of a scene batch across the thread handoff.
#include "runtime/live/live_net_scene_inbox.h"

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <variant>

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
