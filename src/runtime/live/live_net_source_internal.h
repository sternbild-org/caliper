// Share the source's view record and field readers with the network components.
// Each field reader borrows its message on the caller's thread.
// An absent field or a type mismatch gives the caller's fallback.
#pragma once

#include "protocol/net/json.h"
#include "runtime/live/live_net_publication.h"
#include "runtime/live/live_net_scene_inbox.h"
#include "runtime/live/live_net_series_inbox.h"
#include "runtime/live/live_net_snapshot_slots.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace caliper_live {

// The source owns each subscription on the network thread. The network and
// frame lists share the view until both release the last frame and its buffers.
struct NetView : NetPublishedView {
    using NetPublishedView::NetPublishedView;

    // Network thread only.
    uint32_t sub = 0;
    bool     subscribed = false;
    uint32_t subscribe_request = 0;
    bool refused = false, broken = false;
    bool     stopped = false;      // a scene view the frame thread refused for good: never subscribed again

    NetSnapshotSlots snapshots;
    NetSeriesInbox series;
    NetSceneInbox scene;
};

inline bool has_cap(const std::vector<std::string>& caps, const char* cap) {
    return std::find(caps.begin(), caps.end(), cap) != caps.end();
}

inline std::string str_or(const caliper_net::Json* j, const char* fallback) {
    return j && j->is_string() ? j->as_string() : std::string(fallback);
}

inline int64_t int_or(const caliper_net::Json* j, int64_t fallback) {
    int64_t v = 0;
    return j && j->get_i64(&v) ? v : fallback;
}

}  // namespace caliper_live
