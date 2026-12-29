// live_view_segment_check.h: the checks between the memory of a producer and its use by a viewer.
//
// Another process writes the view table and the segments. The reader checks the entry of a view
// before it maps the segment, and the immutable layout of the segment before it uses an offset.
// The functions keep no state, and any thread can call them.
#pragma once

#include "compute/live/live_shm.h"

#include <cstdint>

namespace caliper_live {

// True for a complete entry of a kind that this viewer can show, with sizes that agree.
bool view_entry_ok(const StreamEntry& e);

// True when the mapped header is the segment of this entry and this producer. The check reads the
// header into its own copy, and *checked gets the layout from that copy.
bool view_segment_ok(const CaliperLiveSegmentHeader* h, const StreamEntry& e, int32_t producer,
                     Layout* checked);

}  // namespace caliper_live
