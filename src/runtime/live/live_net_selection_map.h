// Map a selection to the item space of a displayed snapshot.
// The caller lends the view and owns the event detail on the same thread.
// A view with no item space leaves the detail unchanged.
#pragma once

#include "protocol/net/json.h"

#include <cstdint>

namespace caliper_live {

struct NetSelectionView {
    uint32_t kind;
    const caliper_net::Json& offer;
    const caliper_net::Json& shown_data_view;
    const caliper_net::Json& shown_axes;
    const caliper_net::Json& shown_tile;
};

void add_selection_items(const NetSelectionView& v, caliper_net::Json* detail);

}  // namespace caliper_live
