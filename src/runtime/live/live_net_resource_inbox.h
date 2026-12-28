// Keep the latest complete resource versions in order of first arrival.
// Incomplete versions stay on the network thread. The source routes scene resources.
#pragma once

#include "caliper/live_net.h"
#include "compute/live/live_source.h"
#include "protocol/net/wire.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace caliper_live {

// The network thread assembles parts outside the source lock.
// The lock guards the server flag and the complete versions for the frame.
class NetResourceInbox {
public:
    class Parts {
    public:
        bool complete(const caliper_net::wire::Resource& part, caliper_net::wire::WholeResource* whole);
        void reset();

    private:
        caliper_net::wire::SplitResources resource_parts_;
        std::atomic<uint64_t> resource_parts_refused_{0};
    };

    static ReceivedResource receive(const caliper_net::wire::WholeResource& whole);

    void set_available(bool available) { server_resources_ = available; }
    bool available() const { return server_resources_; }
    void publish(const std::string& key, ReceivedResource&& out);
    std::vector<ReceivedResource> take();

private:
    // Each program can have the maximum number of resources at once.
    static constexpr size_t kMaxWaitingResources = size_t(CALIPER_NET_MAX_PROGRAMS) * CALIPER_NET_MAX_RESOURCES;

    bool server_resources_ = false;
    std::map<std::string, std::pair<uint64_t, ReceivedResource>> resources_;
    uint64_t resource_order_ = 0;
};

}  // namespace caliper_live
