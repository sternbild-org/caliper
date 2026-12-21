// Private Linux reader for protocol v2 snapshots. As for Source, all calls
// and destruction run on the reader thread.
#pragma once

#include "compute/live/live_source.h"

namespace caliper_live {

struct SlotSpan {
    const void* data = nullptr;
    size_t bytes = 0;
};

struct StreamSlot {
    int device = -1;
    void* context = nullptr;
    uint64_t key = 0;
    Snapshot snapshot;
    size_t segment_bytes = 0;
    SlotSpan payload, aux, stats;
};

// The session file must name the producer of the control: the same token,
// PID, start time and boot. The test compares stored values only. Only a
// series still uses Source::take on this source.
std::unique_ptr<Source> open_stream_source(const std::string& session, const std::string& file,
                                         std::string* error, OpenFail* why = nullptr);

// A completed frame can still occupy the second claim until its final draw retires.
inline constexpr char kClaimsBusy[] = "Both CUDA slot claims are in use.";

// Enqueue all reads in submit on the supplied non-default stream. Keep its
// context current and its resources alive through completion. The spans stay
// valid until destruction, which drains unfinished work. Each read keeps its
// claim and the reader lock until destruction, also after the source goes. A
// failed drain pins the claim, both mappings and the lock for the rest of the
// process. A null read with an empty error means no newer snapshot was
// available to claim. Retry on the next poll. Other failures set the error.
inline std::unique_ptr<Read> read_slot(Source& source, uint64_t key, uint64_t after_seq,
                                      void* stream, const StreamSubmit& submit, std::string* error = nullptr) {
    return source.read_slot(key, after_seq, stream, submit, error);
}

}  // namespace caliper_live
