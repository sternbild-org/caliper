#include "runtime/draw/key_mask.h"

namespace caliper_draw {
void KeyMasks::poll(std::uint64_t frame) {
    frame_ = frame;
    // A browser copy can finish between two slices of one draw. Keep
    // the same snapshot for the script and its highlights until the next draw.
    if (!frame_active_) collect_readbacks();
}
}
