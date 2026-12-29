// Publishes session frames for an offscreen capture until all command jobs finish.
#pragma once

#include <core/session/session.h>

namespace caliper_host {

// Standalone offscreen tools have no animation loop to consume read replies.
// Drain on each worker notification before the tool takes its picture.
inline std::shared_ptr<const caliper_builder::FrameSnapshot> publish_shot_frame(caliper_builder::Session& session) {
    session.queue().drain();
    auto frame = session.publish_frame();
    while (session.has_command_jobs()) {
        session.queue().wait_for_work();
        session.queue().drain();
        frame = session.publish_frame();
    }
    return frame;
}

}  // namespace caliper_host
