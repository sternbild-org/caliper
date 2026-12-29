// live_view_mapping.h: one view of a session in the memory of this viewer.
//
// ViewMapping owns what the table says about the view, the checked layout, the mapped segment,
// the claims on its slots and the counters of its draws. Only this class and StreamClaim write a
// viewer word of the segment, and only for an admitted viewer. The reader thread makes each call.
// A stream read keeps its claim, the mapping and the admission until its destruction, also after
// its source has gone.
#pragma once

#include "caliper/live.h"
#include "compute/device/device_adapter.h"
#include "compute/live/live_reader_control.h"
#include "compute/live/live_shm.h"
#include "compute/live/live_source.h"

#include <cstdint>
#include <memory>
#include <string>

namespace caliper_live {

// The claim of one pending stream read, on the view mapping that it reads. The
// reader moves a claim only forward, from the reading word to the previous
// word, so the claim clears the word that still holds its slot.
struct StreamClaim {
    std::shared_ptr<Admission> admission;
    std::shared_ptr<void> mapping;
    uint32_t slot;

    ~StreamClaim();
};

class ViewMapping {
public:
    // Map the segment `fd` of a view. False when the entry or the segment does not pass its check.
    bool open(const StreamEntry& e, int fd, int32_t producer, caliper::device::DeviceAdapter& adapter,
              void* device);

    uint64_t key() const { return key_; }
    const std::string& name() const { return name_; }
    uint32_t kind() const { return kind_; }
    // A series has one slot, which no viewer claims.
    bool one_slot() const { return layout_.slot_count == 1; }

    bool take(uint64_t after_seq, Snapshot* out);

    void release_prev();

    void unclaim();

    // Give the producer both slots back, at the end of the source.
    void release_claims();

    void drew(uint64_t seq, uint64_t skipped);

    uint64_t producer_dropped() const { return load_acquire(&hdr_->dropped_client); }

    // The claim of a stream read on the newest snapshot. Null without a text when no newer one
    // is there, or when a publish moved on. The next poll tries again.
    std::unique_ptr<StreamClaim> claim_stream(const std::shared_ptr<Admission>& admission, uint64_t after_seq,
                                              StreamSlot* out, std::string* error);

private:
    // Back to the claim before the last take(): the old current claim is what the view still shows.
    // The client reads viewer_reading_slot before viewer_prev_slot (live_client.cpp). Thus the slot
    // goes back to viewer_reading_slot while viewer_prev_slot still holds it, and the client finds
    // it in one of the two words at each moment. The next take() stores the same slot there again,
    // and release_prev() clears it.
    void restore();
    bool take_series(uint64_t seq, uint64_t after_seq, Snapshot* out);
    uint64_t series_seq_ = 0;
    int64_t series_cut_ = INT64_MAX;

    void fill(uint32_t s, const CaliperLiveSlotMeta& meta, Snapshot* out) const;

    uint64_t    key_ = 0;
    std::string name_;
    uint32_t    kind_ = 0;
    int32_t     dtype_ = 0;
    int32_t     ndim_ = 0;
    int64_t     shape_[4] = {};
    int64_t     aux_count_ = 0;
    uint32_t    cur_ = CALIPER_LIVE_SLOT_NONE;    // our viewer_reading_slot
    uint32_t    prev_ = CALIPER_LIVE_SLOT_NONE;   // our viewer_prev_slot
    Layout      layout_;
    std::shared_ptr<void> mapping_;
    CaliperLiveSegmentHeader* hdr_ = nullptr;
    caliper::device::ExternalMemory memory_;
    CaliperDeviceKind device_ = CALIPER_DEV_CPU;  // POSIX mapping without a device wrapper
};

}  // namespace caliper_live
