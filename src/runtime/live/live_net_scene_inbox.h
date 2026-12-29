// Assemble scene updates and pass each batch to the frame thread.
// The source owns subscriptions and the resource store for the connection.
// An empty queue leaves the output batch unchanged.
#pragma once

#include "protocol/net/wire.h"
#include "runtime/live/scene_piece_form.h"
#include "runtime/live/scene_queue.h"

#include <memory>
#include <string>
#include <variant>

namespace caliper_live {

// The network thread assembles split messages for one view.
// The source mutex guards the queue and stop state on both threads.
class NetSceneInbox {
public:
    using Message = std::variant<caliper_net::wire::SceneUpdate, caliper_net::wire::SceneClear,
                                 caliper_net::wire::SceneTransforms, caliper_net::wire::SceneClasses>;

    static void receive(ScenePieceInbox& resources, const caliper_net::wire::WholeResource& whole);
    caliper_net::wire::SplitUpdates::Result add_piece(const caliper_net::wire::SceneUpdate& piece,
                                                     caliper_net::wire::WholeUpdate* whole, std::string* error);
    // A true result from either operation requests a new scene from the source.
    bool push(const std::shared_ptr<const void>& keep, Message&& msg, const std::string& ignored);
    bool note(const std::string& text);
    bool take(SceneQueue::Batch* batch);
    void stop();

private:
    SceneQueue queue_;
    caliper_net::wire::SplitUpdates splits_;
};

}  // namespace caliper_live
