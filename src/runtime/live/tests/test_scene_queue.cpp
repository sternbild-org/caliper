// What a source keeps of a scene while the display is paused (runtime/live/scene_queue.h).
#include "protocol/net/wire.h"
#include "runtime/live/scene_queue.h"

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace wire = caliper_net::wire;

namespace {
using SceneQ = caliper_live::SceneQueue;
bool qpush(SceneQ& q, caliper_live::SceneItem it) { return caliper_live::scene_queue_push(q, std::move(it)); }
const SceneQ::Items& qitems(const SceneQ& q) { return q.items(); }
bool qwaits(const SceneQ& q) { return q.resync; }

caliper_live::SceneItem sq_update(const std::string& path, const char* part, bool is_static = false) {
    wire::SceneUpdate u;
    u.sub = 1;
    u.view = "world";
    u.path = path;
    u.part = part;
    u.is_static = is_static;
    return caliper_live::SceneItem{nullptr, std::move(u)};
}
caliper_live::SceneItem sq_clear(const std::string& path, bool recursive = false, bool is_static = false,
                                 std::optional<std::vector<std::string>> parts = std::nullopt, bool reset = false) {
    wire::SceneClear c;
    c.sub = 1;
    c.view = "world";
    c.path = path;
    c.recursive = recursive;
    c.is_static = is_static;
    c.parts = std::move(parts);
    c.reset = reset;
    return caliper_live::SceneItem{nullptr, std::move(c)};
}
caliper_live::SceneItem sq_reset() { return sq_clear("", false, false, std::nullopt, true); }
// The queue as text: "reset", "clear <path>", "<path>:<part>", with " static" for a static item.
std::vector<std::string> sq_log(SceneQ& q) {
    std::vector<std::string> out;
    for (const auto& it : qitems(q)) {
        if (const auto* u = std::get_if<wire::SceneUpdate>(&it.msg))
            out.push_back(u->path + ":" + u->part + (u->is_static ? " static" : ""));
        else if (const auto* c = std::get_if<wire::SceneClear>(&it.msg))
            out.push_back(c->reset ? "reset" : "clear " + (c->path.empty() ? std::string("<root>") : c->path));
        else if (const auto* t = std::get_if<wire::SceneTransforms>(&it.msg)) {
            std::string paths;
            for (const std::string& p : t->paths) paths += (paths.empty() ? "" : ",") + p;
            out.push_back("transforms " + paths + (t->is_static ? " static" : ""));
        } else if (const auto* k = std::get_if<wire::SceneClasses>(&it.msg))
            out.push_back(std::string("classes") + (k->is_static ? " static" : "") + " " + std::to_string(k->seq));
        else
            out.push_back(std::get<std::string>(it.msg));
    }
    return out;
}
caliper_live::SceneItem sq_transforms(std::vector<std::string> paths, bool is_static = false) {
    wire::SceneTransforms t;
    t.sub = 1;
    t.view = "world";
    t.paths = std::move(paths);
    t.is_static = is_static;
    return caliper_live::SceneItem{nullptr, std::move(t)};
}
caliper_live::SceneItem sq_classes(uint64_t seq, bool is_static = true) {
    wire::SceneClasses c;
    c.sub = 1;
    c.view = "world";
    c.seq = seq;
    c.is_static = is_static;
    return caliper_live::SceneItem{nullptr, std::move(c)};
}

}  // namespace

// Entity transforms replace a queued message of the same layer whose every path they set again,
// and a class table replaces a queued one of the same layer, so that an arm whose joints move
// every step keeps one message while the display is paused.
TEST_CASE("live/scene queue: entity transforms and class tables keep the newest of each layer") {
    SceneQ q;
    qpush(q, sq_reset());
    qpush(q, sq_transforms({"rig/left", "rig/right"}, true));
    for (int i = 0; i < 9000; ++i) {
        qpush(q, sq_transforms({"arm/link0", "arm/link0/link1"}));
        qpush(q, sq_classes(uint64_t(i), false));
    }
    CHECK(sq_log(q) == std::vector<std::string>{"reset", "transforms rig/left,rig/right static",
                                                "transforms arm/link0,arm/link0/link1", "classes 8999"});
    CHECK_FALSE(qwaits(q));
    // A message that sets only some of a queued one's paths keeps it; a static table stays beside a
    // stamped one; a reset drops both.
    qpush(q, sq_transforms({"arm/link0"}));
    qpush(q, sq_classes(1, true));
    CHECK(sq_log(q) == std::vector<std::string>{"reset", "transforms rig/left,rig/right static",
                                                "transforms arm/link0,arm/link0/link1", "classes 8999",
                                                "transforms arm/link0", "classes static 1"});
    qpush(q, sq_reset());
    CHECK(sq_log(q) == std::vector<std::string>{"reset"});
}

TEST_CASE("live/scene queue: replacements keep order across a view move and a drain") {
    SceneQ original;
    qpush(original, sq_update("arm-2", CALIPER_NET_PART_POINTS));
    qpush(original, sq_update("arm/joint", CALIPER_NET_PART_LINES));
    qpush(original, sq_transforms({"arm", "left"}));
    qpush(original, sq_transforms({"arm", "right"}));
    qpush(original, sq_classes(1));

    SceneQ q = std::move(original);
    qpush(q, sq_clear("arm", true));
    qpush(q, sq_update("arm-2", CALIPER_NET_PART_POINTS));
    qpush(q, sq_transforms({"left", "arm"}));
    qpush(q, sq_classes(2));
    CHECK(sq_log(q) == std::vector<std::string>{"transforms arm,right", "clear arm", "arm-2:points",
                                                "transforms left,arm", "classes static 2"});

    auto taken = q.take_items();
    CHECK(taken.items.size() == 5);
    CHECK(qitems(q).empty());
    qpush(q, sq_update("arm-2", CALIPER_NET_PART_POINTS));
    qpush(q, sq_transforms({"arm", "right", "left"}));
    qpush(q, sq_classes(3));
    CHECK(sq_log(q) == std::vector<std::string>{"arm-2:points", "transforms arm,right,left", "classes static 3"});
    CHECK(taken.items.size() == 5);

    // A partial match on "arm" must not hide later subsets of the new batch.
    qpush(q, sq_transforms({"arm", "wrist"}));
    qpush(q, sq_transforms({"left"}));
    qpush(q, sq_transforms({"right"}));
    qpush(q, sq_transforms({"right", "arm", "left"}));
    CHECK(sq_log(q) == std::vector<std::string>{"arm-2:points", "classes static 3", "transforms arm,wrist",
                                                "transforms right,arm,left"});
}

// While the display is paused a source keeps what SceneView::apply would leave: a clear removes
// the queued updates it removes and the clears it covers, so that clearing and logging one entity
// every step keeps one clear and one update; resets and clears are never dropped.
TEST_CASE("live/scene queue: a clear drops the queued updates it removes and the clears it covers; resets stay") {
    SceneQ q;
    qpush(q, sq_reset());
    qpush(q, sq_update("", CALIPER_NET_PART_LINES, true));
    for (int i = 0; i < 9000; ++i) {
        qpush(q, sq_clear("cloud"));
        qpush(q, sq_update("cloud", CALIPER_NET_PART_POINTS));
    }
    CHECK(sq_log(q) == std::vector<std::string>{"reset", ":lines static", "clear cloud", "cloud:points"});
    CHECK_FALSE(qwaits(q));
    // What a clear keeps: a static item (unless it is static itself), a part it does not name, a
    // path it does not reach.
    SceneQ k;
    qpush(k, sq_update("a", CALIPER_NET_PART_POINTS, true));
    qpush(k, sq_update("a", CALIPER_NET_PART_MESH));
    qpush(k, sq_update("ab", CALIPER_NET_PART_POINTS));
    qpush(k, sq_update("a/b", CALIPER_NET_PART_POINTS));
    qpush(k, sq_clear("a", true, false, std::vector<std::string>{CALIPER_NET_PART_POINTS}));
    CHECK(sq_log(k) == std::vector<std::string>{"a:points static", "a:mesh", "ab:points", "clear a"});
    // A static recursive clear of the root removes everything queued, the earlier clear included.
    qpush(k, sq_clear("", true, true));
    CHECK(sq_log(k) == std::vector<std::string>{"clear <root>"});
    // A recursive clear reaches a descendant whose parent has no queued update.
    qpush(k, sq_update("arm/joint", CALIPER_NET_PART_POINTS));
    qpush(k, sq_update("arms/joint", CALIPER_NET_PART_POINTS));
    qpush(k, sq_clear("arm", true));
    CHECK(sq_log(k) == std::vector<std::string>{"clear <root>", "arms/joint:points", "clear arm"});
}

// A sender that clears ever new paths while the display is paused: past kSceneQueueMax messages
// the queue empties and waits for the scene's next state, which the source asks for; nothing but
// that state's reset is queued meanwhile.
TEST_CASE("live/scene queue: past kSceneQueueMax messages the queue waits for the scene's next state") {
    SceneQ q;
    qpush(q, sq_reset());
    qpush(q, sq_update("", CALIPER_NET_PART_LINES, true));
    bool asked = false;
    for (size_t i = 0; i < caliper_live::kSceneQueueMax + 10; ++i) asked = qpush(q, sq_clear("c/" + std::to_string(i))) || asked;
    CHECK(asked);
    CHECK(qwaits(q));
    CHECK(qitems(q).empty());
    CHECK_FALSE(qpush(q, sq_update("x", CALIPER_NET_PART_POINTS)));
    CHECK(qitems(q).empty());
    qpush(q, sq_reset());
    CHECK_FALSE(qwaits(q));
    CHECK(sq_log(q) == std::vector<std::string>{"reset"});
}
