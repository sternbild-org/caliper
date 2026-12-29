// Keep the current selection in each item space and the axes that display it.
// The source owns the connection. A full map accepts only updates to known spaces.
#pragma once

#include "compute/live/live_source.h"
#include "protocol/net/wire.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace caliper_live {

// The source mutex guards the selections and axes across both threads.
// The network thread decodes the messages before it takes the mutex.
class NetSelectionState {
public:
    static LinkedSelection decode(const caliper_net::wire::Selection& s);
    static std::vector<ItemAxis> axes_for(const caliper_net::wire::Views& v);

    void publish(LinkedSelection selection);
    void publish_axes(std::vector<ItemAxis> axes);
    void clear();
    uint64_t copy_to(std::vector<LinkedSelection>* out) const;
    std::vector<ItemAxis> item_axes() const { return item_axes_; }

private:
    std::map<std::string, LinkedSelection> selections_;
    uint64_t sel_version_ = 0;
    std::vector<ItemAxis> item_axes_;
};

}  // namespace caliper_live
