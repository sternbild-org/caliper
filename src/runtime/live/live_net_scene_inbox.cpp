// Keep connection resources separate from each view's split updates and queue.
#include "runtime/live/live_net_scene_inbox.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace caliper_live {

namespace wire = caliper_net::wire;

void NetSceneInbox::receive(ScenePieceInbox& resources, const wire::WholeResource& whole) {
    const auto& r = whole.resource;
    resources.take(r, whole.keep ? whole.keep
                                 : std::make_shared<const std::vector<uint8_t>>(r.data.data, r.data.data + r.data.size));
}

wire::SplitUpdates::Result NetSceneInbox::add_piece(const wire::SceneUpdate& piece, wire::WholeUpdate* whole,
                                                   std::string* error) {
    return splits_.add(piece, whole, error);
}

bool NetSceneInbox::push(const std::shared_ptr<const void>& keep, Message&& msg, const std::string& ignored) {
    bool again = false;
    if (!ignored.empty()) again = note(ignored);
    SceneItem item;
    item.keep = keep;
    std::visit([&](auto& x) { item.msg = std::move(x); }, msg);
    return scene_queue_push(queue_, std::move(item)) || again;
}

bool NetSceneInbox::note(const std::string& text) {
    return scene_queue_push(queue_, SceneItem{nullptr, text});
}

bool NetSceneInbox::take(SceneQueue::Batch* batch) {
    if (queue_.items().empty()) return false;
    *batch = queue_.take_items();
    return true;
}

void NetSceneInbox::stop() {
    queue_.clear_items();
    queue_.stopped = true;
}

}  // namespace caliper_live
