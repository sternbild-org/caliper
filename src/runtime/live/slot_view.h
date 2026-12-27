// A live view releases or retains its claim after the host accepts the frame.
#pragma once

#include "compute/live/live_source.h"
#include "runtime/embed/slot_image.h"

namespace caliper_live {

struct SlotView {
    virtual ~SlotView() = default;
    virtual ReadStatus take(const std::shared_ptr<Source>& source, uint64_t key, uint64_t seq,
                            uint32_t kind, Snapshot& snapshot, std::string& error) = 0;
    // Image views retain the displayed frame. Typed views need the claim only
    // until the upload returns. A refused replacement leaves the old frame intact.
    std::shared_ptr<SlotImage> image;
    virtual void finish(bool adopted) = 0;
};

struct SlotSource {
    virtual ~SlotSource() = default;
    virtual std::unique_ptr<Source> open(const std::string& session, const std::string& path,
                                         std::string& error, OpenFail& fail) = 0;
    virtual std::unique_ptr<SlotView> view() = 0;
};

}  // namespace caliper_live
