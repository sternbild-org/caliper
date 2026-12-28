// shared_source.h: the viewer's end of a shared-memory session as a Source.
//
// The viewer connects to the socket of a session (live_socket.h) and maps each segment
// that the producer sends. The open connection is its claim, and its end says that the
// producer has gone. The adapter retains the published pages through the final draw.
// Only the reader thread changes a claim. An invalid layout cannot supply a snapshot.
#pragma once

#include "caliper/live.h"
#include "caliper/live_net.h"
#include "compute/device/device_adapter.h"
#include "compute/live/live_reader_control.h"
#include "compute/live/live_shm.h"
#include "compute/live/live_socket.h"
#include "compute/live/live_source.h"
#include "compute/live/live_view_segment_check.h"
#include "compute/live/stream_slot.h"

#include <caliper/tensor.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace caliper_live {

// The claim of one pending stream read, on the view mapping that it reads. The
// reader moves a claim only forward, from the reading word to the previous
// word, so the claim clears the word that still holds its slot.
struct StreamClaim {
    std::shared_ptr<Admission> admission;
    std::shared_ptr<void> mapping;
    uint32_t slot;

    ~StreamClaim() {
        if (!admission->held()) return;
        auto* h = static_cast<CaliperLiveSegmentHeader*>(mapping.get());
        if (load_seqcst(&h->viewer_reading_slot) == slot)
            store_seqcst(&h->viewer_reading_slot, CALIPER_LIVE_SLOT_NONE);
        else if (load_seqcst(&h->viewer_prev_slot) == slot)
            store_seqcst(&h->viewer_prev_slot, CALIPER_LIVE_SLOT_NONE);
    }
};

// One view of a session in the memory of this viewer: what the table says about it, the checked
// layout, the mapped segment, the claims on its slots and the counters of its draws. Only this
// class and StreamClaim write a viewer word of the segment, and only for an admitted viewer.
class ViewMapping {
public:
    // Map the segment `fd` of a view. False when the entry or the segment does not pass its check.
    bool open(const StreamEntry& e, int fd, int32_t producer, caliper::device::DeviceAdapter& adapter,
              void* device) {
        if (!view_entry_ok(e)) return false;
        std::string reason;
        caliper::device::SegmentFile file{fd};
        auto buffer = adapter.open_segment({{}, e.segment_bytes, 0, &file, device}, reason);
        if (!buffer) return false;
        memory_ = std::move(buffer->memory);
        memory_.read_only = true;
        mapping_ = {memory_.owner, buffer->host_pointer};
        device_ = memory_.kind == caliper::device::ExternalKind::HostMemory ? CALIPER_DEV_CPU : adapter.kind();
        auto* h = static_cast<CaliperLiveSegmentHeader*>(mapping_.get());
        if (!view_segment_ok(h, e, producer, &layout_)) return false;
        key_ = e.view_id;
        name_ = e.name;
        kind_ = e.kind;
        dtype_ = e.dtype;
        ndim_ = (int32_t)e.ndim;
        for (int i = 0; i < 4; ++i) shape_[i] = e.shape[i];
        aux_count_ = e.aux_count;
        hdr_ = h;
        return true;
    }

    uint64_t key() const { return key_; }
    const std::string& name() const { return name_; }
    uint32_t kind() const { return kind_; }
    // A series has one slot, which no viewer claims.
    bool one_slot() const { return layout_.slot_count == 1; }

    bool take(uint64_t after_seq, Snapshot* out) {
        CaliperLiveSegmentHeader* h = hdr_;
        uint64_t seq = load_acquire(&h->seq);
        if (seq == 0 || seq == after_seq) return false;

        if (layout_.slot_count == 1) {
            // SERIES: one never-claimed slot. Read its meta between two equal
            // seq loads (the client rewrites it on every publish).
            CaliperLiveSlotMeta meta{};
            bool ok = false;
            for (int tries = 0; tries < 4 && !ok; ++tries) {
                meta = h->slot[0];
                __atomic_thread_fence(__ATOMIC_ACQUIRE);
                const uint64_t again = load_acquire(&h->seq);
                ok = again == seq && meta.seq == seq;
                seq = again;
            }
            if (!ok || meta.seq <= after_seq) return false;
            fill(0, meta, out);
            return true;
        }

        // Keep protecting what the view shows (a points view draws its payload
        // every frame) while claiming the newest: prev first, then the claim
        // (the viewer half of the Dekker pair in live.h).
        const uint32_t old = cur_;
        store_seqcst(&h->viewer_prev_slot, old);
        prev_ = old;
        uint32_t s = CALIPER_LIVE_SLOT_NONE;
        for (int tries = 0; tries < 8; ++tries) {
            const uint32_t p = load_seqcst(&h->published_slot);
            if (p >= layout_.slot_count) break;
            store_seqcst(&h->viewer_reading_slot, p);
            if (load_seqcst(&h->published_slot) == p) { s = p; break; }
        }
        if (s == CALIPER_LIVE_SLOT_NONE) {   // client is publishing fast; next frame
            restore();
            return false;
        }
        const CaliperLiveSlotMeta meta = h->slot[s];
        if (meta.seq <= after_seq) {
            restore();
            return false;
        }
        if (kind_ == CALIPER_LIVE_KIND_AUDIO &&
            (meta.sample_rate < CALIPER_NET_AUDIO_MIN_RATE_HZ ||
             meta.sample_rate > CALIPER_NET_AUDIO_MAX_RATE_HZ)) {
            restore();
            return false;
        }
        cur_ = s;
        fill(s, meta, out);
        return true;
    }

    void release_prev() {
        if (prev_ == CALIPER_LIVE_SLOT_NONE) return;
        store_seqcst(&hdr_->viewer_prev_slot, CALIPER_LIVE_SLOT_NONE);
        prev_ = CALIPER_LIVE_SLOT_NONE;
    }

    void unclaim() {
        if (layout_.slot_count == 1) return;
        restore();
    }

    // Give the producer both slots back, at the end of the source.
    void release_claims() {
        store_seqcst(&hdr_->viewer_prev_slot, CALIPER_LIVE_SLOT_NONE);
        store_seqcst(&hdr_->viewer_reading_slot, CALIPER_LIVE_SLOT_NONE);
    }

    void drew(uint64_t seq, uint64_t skipped) {
        store_release(&hdr_->viewer_seq, seq);
        if (skipped) fetch_add(&hdr_->skipped_viewer, skipped);
    }

    uint64_t producer_dropped() const { return load_acquire(&hdr_->dropped_client); }

    // The claim of a stream read on the newest snapshot. Null without a text when no newer one
    // is there, or when a publish moved on. The next poll tries again.
    std::unique_ptr<StreamClaim> claim_stream(const std::shared_ptr<Admission>& admission, uint64_t after_seq,
                                              StreamSlot* out, std::string* error) {
        auto fail = [&](const char* reason) -> std::unique_ptr<StreamClaim> {
            if (error) *error = reason;
            return {};
        };
        auto* h = hdr_;
        const uint32_t s = load_seqcst(&h->published_slot);
        const uint32_t old = load_seqcst(&h->viewer_reading_slot);
        const uint32_t prev = load_seqcst(&h->viewer_prev_slot);
        if (s == CALIPER_LIVE_SLOT_NONE) return {};
        if (s >= layout_.slot_count) return fail("Invalid published stream slot.");
        // A held slot has stable metadata. A poll of the current frame needs
        // no new claim, even while its predecessor is still on display.
        const bool held = s == old || s == prev;
        if (held && h->slot[s].seq <= after_seq) return {};
        if (old != CALIPER_LIVE_SLOT_NONE && prev != CALIPER_LIVE_SLOT_NONE)
            return fail(caliper_live::kClaimsBusy);
        if (held) return fail("The published stream slot already has a reader claim.");

        std::unique_ptr<StreamClaim> claim(new StreamClaim{admission, mapping_, s});
        // Writers load reading before previous. Never reverse this transfer,
        // even when a concurrent publish invalidates the provisional claim.
        if (old != CALIPER_LIVE_SLOT_NONE) store_seqcst(&h->viewer_prev_slot, old);
        store_seqcst(&h->viewer_reading_slot, s);
        if (load_seqcst(&h->published_slot) != s) return {};  // Lost the publication race. Retry next poll.
        const CaliperLiveSlotMeta meta = h->slot[s];
        if (kind_ == CALIPER_LIVE_KIND_POINTS &&
            ((meta.points_dims != 2 && meta.points_dims != 3) || meta.label_count < 0 ||
             (meta.label_count && !aux_count_))) return fail("Invalid stream point metadata.");
        if (meta.stats_count < 0 || (uint64_t)meta.stats_count > layout_.stats_bytes / sizeof(float))
            return fail("Invalid stream slot statistics.");
        if (meta.seq <= after_seq) return {};

        // header_ok checked all regions together against the backed mapping.
        // Only the claimed metadata can narrow the meaningful stats extent.
        out->key = key_;
        fill(s, meta, &out->snapshot);
        const auto& snap = out->snapshot;
        const auto* base = static_cast<const uint8_t*>(snap.host_base);
        out->segment_bytes = layout_.segment_bytes;
        out->payload = {base + snap.byte_offset, layout_.payload_bytes};
        if (snap.aux_count) out->aux = {base + snap.aux_offset, (size_t)snap.aux_count * sizeof(float)};
        out->stats = {snap.stats, (size_t)snap.stats_count * sizeof(float)};
        return claim;
    }

private:
    // Back to the claim before the last take(): the old current claim is what the view still shows.
    // The client reads viewer_reading_slot before viewer_prev_slot (live_client.cpp). Thus the slot
    // goes back to viewer_reading_slot while viewer_prev_slot still holds it, and the client finds
    // it in one of the two words at each moment. The next take() stores the same slot there again,
    // and release_prev() clears it.
    void restore() {
        store_seqcst(&hdr_->viewer_reading_slot, prev_);
        cur_ = prev_;
    }

    void fill(uint32_t s, const CaliperLiveSlotMeta& meta, Snapshot* out) const {
        out->memory = memory_;
        out->device = device_;
        out->device_index = 0;  // local mappings use the session device
        out->host_base = mapping_.get();
        out->byte_offset = layout_.slot_offset[s];
        out->aux_offset = aux_count_ ? layout_.aux_offset[s] : 0;
        out->aux_count = aux_count_;
        out->kind = kind_;
        out->dtype = dtype_;
        out->ndim = ndim_;
        for (int i = 0; i < 4; ++i) out->shape[i] = shape_[i];
        out->colormap = meta.colormap;
        out->flags = meta.flags;
        out->vmin = meta.vmin;
        out->vmax = meta.vmax;
        // Written by the client's GPU work (aminmax, bbox, histogram range);
        // complete because the client publishes only after its event completed.
        out->stats = (const float*)((const uint8_t*)mapping_.get() + layout_.stats_offset[s]);
        const int32_t cap = (int32_t)(layout_.stats_bytes / sizeof(float));
        out->stats_count = std::max(0, std::min(meta.stats_count > 0 ? meta.stats_count : 2, cap));
        out->series_total = meta.series_total;
        out->points_dims = meta.points_dims;
        out->label_count = meta.label_count;
        out->slot = s;
        out->seq = meta.seq;
        out->stamp_ns = meta.stamp_ns;
        out->sample_rate = (kind_ == CALIPER_LIVE_KIND_AUDIO) ? meta.sample_rate : 0u;
    }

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

class ShmSource : public Source {
public:
    // `streams`: see ReaderControl. `adapter` maps the segments of the views.
    ShmSource(std::unique_ptr<SessionConnection> connection, std::shared_ptr<void> control,
              caliper::device::DeviceAdapter& adapter, std::shared_ptr<void> device,
              caliper::device::DeviceAdapter* streams)
        : control_(std::move(connection), std::move(control), streams), adapter_(adapter),
          device_(std::move(device)) {}

    ~ShmSource() override {
        if (!control_.admitted()) return;
        // Give the producer every slot back and stop the heartbeat at once. The claims
        // of a stream source belong to its pending reads (claim_slot).
        if (!control_.stream_reads()) {
            for (auto& m : maps_) m.release_claims();
        }
        control_.detach();
    }

    std::string label() const override { return control_.session(); }
    std::string script() const override { return control_.script(); }
    uint64_t start_unix_ms() const override { return control_.start_unix_ms(); }
    int32_t producer_pid() const override { return control_.producer_pid(); }

    bool producer_alive() override {
        receive();
        return control_.admitted() && !control_.ended() && !control_.closed();
    }
    // The producer stores the mark before it ends the connection.
    bool producer_lost() override { return control_.ended() && !control_.closed(); }

    void heartbeat() override { control_.heartbeat(); }

    bool sync(std::vector<SourceView>* views) override {
        if (!control_.admitted()) return false;
        receive();
        read_table();
        for (auto& row : rows_) {
            if (row.asked || control_.connection().open_requests() == CALIPER_LIVE_MAX_VIEWS) continue;
            row.asked = true;
            control_.connection().request(row.entry.view_id);
        }
        if (!std::exchange(changed_, false)) return false;
        views->clear();
        for (const auto& row : rows_)
            if (const ViewMapping* m = find(row.entry.view_id)) views->push_back({m->key(), m->name(), m->kind()});
        return true;
    }

    std::string view_failure() override { return std::exchange(view_failure_, {}); }

    bool take(uint64_t key, uint64_t after_seq, Snapshot* out) override {
        ViewMapping* m = find(key);
        if (!m || !control_.admitted()) return false;
        // A stream source claims a snapshot slot only for a read (read_slot).
        if (control_.stream_reads() && !m->one_slot()) return false;
        return m->take(after_seq, out);
    }

    void release_prev(uint64_t key) override {
        ViewMapping* m = find(key);
        if (!m || !control_.admitted()) return;
        m->release_prev();
    }

    void unclaim(uint64_t key) override {
        if (control_.stream_reads()) return;   // each pending read releases its own claim
        ViewMapping* m = find(key);
        if (!m || !control_.admitted()) return;
        m->unclaim();
    }

    void drew(uint64_t key, uint64_t seq, uint64_t skipped) override {
        ViewMapping* m = find(key);
        if (!m || !control_.admitted()) return;
        m->drew(seq, skipped);
    }

    uint64_t producer_dropped(uint64_t key) override {
        ViewMapping* m = find(key);
        return m ? m->producer_dropped() : 0;
    }

protected:
    // One view of the table. Its segment arrives after the request for it.
    struct Row {
        StreamEntry entry;
        bool asked = false;
    };

    void read_table() {
        std::vector<StreamEntry> table;
        if (!control_.read_table(&gen_seen_, &table)) return;
        changed_ = true;
        std::vector<Row> rows;
        std::vector<ViewMapping> maps;
        for (auto& e : table) {
            if (e.state != CALIPER_LIVE_ENTRY_ACTIVE) continue;
            e.name[CALIPER_LIVE_NAME_MAX - 1] = '\0';
            const auto old = std::find_if(rows_.begin(), rows_.end(),
                                          [&](const Row& r) { return r.entry.view_id == e.view_id; });
            rows.push_back({e, old != rows_.end() && old->asked});
            if (ViewMapping* have = find(e.view_id)) maps.push_back(std::move(*have));
        }
        rows_ = std::move(rows);
        maps_ = std::move(maps);   // dropped entries release their mapping and buffer
    }

    // Map each segment that has arrived. A view that left the table needs none.
    void receive() {
        control_.connection().receive([&](uint64_t stream_id, int file, const std::string& reason) {
            const auto row = std::find_if(rows_.begin(), rows_.end(),
                                          [&](const Row& r) { return r.entry.view_id == stream_id; });
            if (row == rows_.end() || find(stream_id)) return;
            if (!reason.empty()) view_failure_ = std::string("view '") + row->entry.name + "': " + reason;
            ViewMapping m;
            if (file < 0 || !m.open(row->entry, file, control_.producer_pid(), adapter_, device_.get())) return;
            maps_.push_back(std::move(m));
            changed_ = true;
        });
    }

    ViewMapping* find(uint64_t key) {
        for (auto& m : maps_)
            if (m.key() == key) return &m;
        return nullptr;
    }

    ReaderControl control_;   // goes last, so each mapping goes before the connection
    caliper::device::DeviceAdapter& adapter_;
    std::shared_ptr<void> device_;
    uint64_t gen_seen_ = UINT64_MAX;
    std::vector<Row> rows_;          // the last table
    std::vector<ViewMapping> maps_;  // the views of it that have arrived
    bool changed_ = false;           // rows_ or maps_ changed since the last sync()
    std::string view_failure_;
};

// Map the control segment of an admitted connection, and check it before its first use.
// Null with *error on failure.
std::shared_ptr<void> map_control(SessionConnection& connection, std::string* error);

}  // namespace caliper_live
