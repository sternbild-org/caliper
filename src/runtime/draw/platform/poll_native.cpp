// Collects completed key mask readbacks for native draws.
#include "runtime/draw/key_mask.h"

namespace caliper_draw {
bool KeyMasks::flush_on_release(bool) {
    // Native callers can write masks without a borrowed view.
    return true;
}

void KeyMasks::poll(std::uint64_t frame) {
    frame_ = frame;
    // A native draw has no browser yield point. The caller can use each completed copy.
    collect_readbacks();
}
}
