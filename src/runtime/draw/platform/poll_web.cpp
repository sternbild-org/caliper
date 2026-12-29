// Collects key mask updates between browser draws to keep each draw consistent.
#include "runtime/draw/key_mask.h"

namespace caliper_draw {
bool KeyMasks::flush_on_release(bool has_key_spaces) {
    // The browser controller can release a view after the VM. A second flush
    // could publish a newer copy from a different slice.
    return has_key_spaces;
}

void KeyMasks::poll(std::uint64_t frame) {
    frame_ = frame;
    // A browser copy can finish between two slices of one draw. Keep
    // the same snapshot for the script and its highlights until the next draw.
    if (!frame_active_) collect_readbacks();
}
}
