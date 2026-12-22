#include "runtime/draw/key_mask.h"

namespace caliper_draw {
void KeyMasks::poll(std::uint64_t frame) {
    frame_ = frame;
    // A native draw has no browser yield point. The caller can use each completed copy.
    collect_readbacks();
}
}
