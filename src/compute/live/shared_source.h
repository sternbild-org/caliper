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
#include "compute/live/live_shm.h"
#include "compute/live/live_socket.h"
#include "compute/live/live_source.h"
#include "compute/live/live_view_segment_check.h"

#include <caliper/tensor.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace caliper_live {

inline std::string cstr(const char* p, size_t cap) { return std::string(p, strnlen(p, cap)); }

// The admission of this viewer: its connection and the control mapping. The source
// shares it with the claim of each pending stream read. The connection thus ends only
// after the source and the last such claim have gone, and each claim clears its word
// before it drops its reference. The producer frees all claims at the end of the
// connection, so it must not end while a kernel still reads a claimed slot. A fork child
// has the object but not the connection (ProcessFd), and then neither the child nor its
// claims write a viewer word.
struct Admission {
    std::unique_ptr<SessionConnection> connection;
    std::shared_ptr<void> control;
    bool held() const { return connection->held(); }
};

// The session as one viewer sees it: the identity of the session and its producer, the
// admission of the viewer, the mode of its reads and its heartbeat. Of the viewer, only this
// class writes a word of the control. The reader thread makes each call.
class ReaderControl {
public:
    // `streams`: the adapter of a source that supplies each snapshot through read_slot().
    // Null for a source that supplies them through take().
    ReaderControl(std::unique_ptr<SessionConnection> connection, std::shared_ptr<void> control,
                  caliper::device::DeviceAdapter* streams)
        : ctl_(static_cast<CaliperLiveControl*>(control.get())), streams_(streams) {
        admission_ = std::make_shared<Admission>(Admission{std::move(connection), std::move(control)});
        session_ = cstr(ctl_->session, sizeof ctl_->session);
        script_ = cstr(ctl_->script, sizeof ctl_->script);
        pid_ = ctl_->client_pid;
        start_ms_ = ctl_->start_unix_ms;
    }

    const std::string& session() const { return session_; }
    const std::string& script() const { return script_; }
    uint64_t start_unix_ms() const { return start_ms_; }
    int32_t producer_pid() const { return pid_; }

    // The viewer words of the session belong to the source that has the connection.
    // A fork child has the object but not the connection.
    bool admitted() const { return admission_->held(); }
    // A claim keeps the admission past the end of its source.
    const std::shared_ptr<Admission>& admission() const { return admission_; }
    SessionConnection& connection() { return *admission_->connection; }
    bool ended() const { return admission_->connection->ended(); }
    bool closed() const { return load_acquire(&ctl_->state) == CALIPER_LIVE_SESSION_CLOSED; }

    bool stream_reads() const { return streams_ != nullptr; }
    caliper::device::DeviceAdapter* streams() const { return streams_; }

    void heartbeat() {
        if (admitted()) store_release(&ctl_->viewer_heartbeat_ns, now_ns());
    }
    // Stop the heartbeat at once. Only an admitted viewer calls this.
    void detach() { store_release(&ctl_->viewer_heartbeat_ns, (uint64_t)0); }

    // Seqlock read of the table: equal, even generations around the copy. False when the
    // table is the one of *seen and when it is torn. The next call reads a torn table again.
    bool read_table(uint64_t* seen, std::vector<StreamEntry>* table) const {
        const uint64_t g1 = load_acquire(&ctl_->generation);
        if (g1 == *seen || (g1 & 1)) return false;
        table->assign(ctl_->views, ctl_->views + CALIPER_LIVE_MAX_VIEWS);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&ctl_->generation, __ATOMIC_RELAXED) != g1) return false;
        *seen = g1;
        return true;
    }

private:
    std::shared_ptr<Admission> admission_;   // shared with pending stream reads
    CaliperLiveControl* ctl_;
    caliper::device::DeviceAdapter* streams_;
    std::string session_;
    std::string script_;
    int32_t     pid_ = 0;
    uint64_t    start_ms_ = 0;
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
            for (auto& m : maps_) {
                store_seqcst(&m.hdr->viewer_prev_slot, CALIPER_LIVE_SLOT_NONE);
                store_seqcst(&m.hdr->viewer_reading_slot, CALIPER_LIVE_SLOT_NONE);
            }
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
            if (const Mapped* m = find(row.entry.view_id)) views->push_back({m->key, m->name, m->kind});
        return true;
    }

    std::string view_failure() override { return std::exchange(view_failure_, {}); }

    bool take(uint64_t key, uint64_t after_seq, Snapshot* out) override {
        Mapped* m = find(key);
        if (!m || !control_.admitted()) return false;
        // A stream source claims a snapshot slot only for a read (read_slot).
        if (control_.stream_reads() && m->layout.slot_count != 1) return false;
        CaliperLiveSegmentHeader* h = m->hdr;
        uint64_t seq = load_acquire(&h->seq);
        if (seq == 0 || seq == after_seq) return false;

        if (m->layout.slot_count == 1) {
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
            fill(*m, 0, meta, out);
            return true;
        }

        // Keep protecting what the view shows (a points view draws its payload
        // every frame) while claiming the newest: prev first, then the claim
        // (the viewer half of the Dekker pair in live.h).
        const uint32_t old = m->cur;
        store_seqcst(&h->viewer_prev_slot, old);
        m->prev = old;
        uint32_t s = CALIPER_LIVE_SLOT_NONE;
        for (int tries = 0; tries < 8; ++tries) {
            const uint32_t p = load_seqcst(&h->published_slot);
            if (p >= m->layout.slot_count) break;
            store_seqcst(&h->viewer_reading_slot, p);
            if (load_seqcst(&h->published_slot) == p) { s = p; break; }
        }
        if (s == CALIPER_LIVE_SLOT_NONE) {   // client is publishing fast; next frame
            restore(*m);
            return false;
        }
        const CaliperLiveSlotMeta meta = h->slot[s];
        if (meta.seq <= after_seq) {
            restore(*m);
            return false;
        }
        if (m->kind == CALIPER_LIVE_KIND_AUDIO &&
            (meta.sample_rate < CALIPER_NET_AUDIO_MIN_RATE_HZ ||
             meta.sample_rate > CALIPER_NET_AUDIO_MAX_RATE_HZ)) {
            restore(*m);
            return false;
        }
        m->cur = s;
        fill(*m, s, meta, out);
        return true;
    }

    void release_prev(uint64_t key) override {
        Mapped* m = find(key);
        if (!m || m->prev == CALIPER_LIVE_SLOT_NONE || !control_.admitted()) return;
        store_seqcst(&m->hdr->viewer_prev_slot, CALIPER_LIVE_SLOT_NONE);
        m->prev = CALIPER_LIVE_SLOT_NONE;
    }

    void unclaim(uint64_t key) override {
        if (control_.stream_reads()) return;   // each pending read releases its own claim
        Mapped* m = find(key);
        if (!m || m->layout.slot_count == 1 || !control_.admitted()) return;
        restore(*m);
    }

    void drew(uint64_t key, uint64_t seq, uint64_t skipped) override {
        Mapped* m = find(key);
        if (!m || !control_.admitted()) return;
        store_release(&m->hdr->viewer_seq, seq);
        if (skipped) fetch_add(&m->hdr->skipped_viewer, skipped);
    }

    uint64_t producer_dropped(uint64_t key) override {
        Mapped* m = find(key);
        return m ? load_acquire(&m->hdr->dropped_client) : 0;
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
        std::vector<Mapped> maps;
        for (auto& e : table) {
            if (e.state != CALIPER_LIVE_ENTRY_ACTIVE) continue;
            e.name[CALIPER_LIVE_NAME_MAX - 1] = '\0';
            const auto old = std::find_if(rows_.begin(), rows_.end(),
                                          [&](const Row& r) { return r.entry.view_id == e.view_id; });
            rows.push_back({e, old != rows_.end() && old->asked});
            if (Mapped* have = find(e.view_id)) maps.push_back(std::move(*have));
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
            Mapped m;
            if (file < 0 || !map_view(row->entry, file, &m)) return;
            maps_.push_back(std::move(m));
            changed_ = true;
        });
    }

    struct Mapped {
        uint64_t    key = 0;
        std::string name;
        uint32_t    kind = 0;
        int32_t     dtype = 0;
        int32_t     ndim = 0;
        int64_t     shape[4] = {};
        int64_t     aux_count = 0;
        uint32_t    cur = CALIPER_LIVE_SLOT_NONE;    // our viewer_reading_slot
        uint32_t    prev = CALIPER_LIVE_SLOT_NONE;   // our viewer_prev_slot
        Layout      layout;
        std::shared_ptr<void> mapping;
        CaliperLiveSegmentHeader* hdr = nullptr;
        caliper::device::ExternalMemory memory;
        CaliperDeviceKind device = CALIPER_DEV_CPU;  // POSIX mapping without a device wrapper
    };

    // Back to the claim before the last take(): the old current claim is what the view still shows.
    // The client reads viewer_reading_slot before viewer_prev_slot (live_client.cpp). Thus the slot
    // goes back to viewer_reading_slot while viewer_prev_slot still holds it, and the client finds
    // it in one of the two words at each moment. The next take() stores the same slot there again,
    // and release_prev() clears it.
    void restore(Mapped& m) {
        store_seqcst(&m.hdr->viewer_reading_slot, m.prev);
        m.cur = m.prev;
    }

    void fill(const Mapped& m, uint32_t s, const CaliperLiveSlotMeta& meta, Snapshot* out) {
        out->memory = m.memory;
        out->device = m.device;
        out->device_index = 0;  // local mappings use the session device
        out->host_base = m.mapping.get();
        out->byte_offset = m.layout.slot_offset[s];
        out->aux_offset = m.aux_count ? m.layout.aux_offset[s] : 0;
        out->aux_count = m.aux_count;
        out->kind = m.kind;
        out->dtype = m.dtype;
        out->ndim = m.ndim;
        for (int i = 0; i < 4; ++i) out->shape[i] = m.shape[i];
        out->colormap = meta.colormap;
        out->flags = meta.flags;
        out->vmin = meta.vmin;
        out->vmax = meta.vmax;
        // Written by the client's GPU work (aminmax, bbox, histogram range);
        // complete because the client publishes only after its event completed.
        out->stats = (const float*)((const uint8_t*)m.mapping.get() + m.layout.stats_offset[s]);
        const int32_t cap = (int32_t)(m.layout.stats_bytes / sizeof(float));
        out->stats_count = std::max(0, std::min(meta.stats_count > 0 ? meta.stats_count : 2, cap));
        out->series_total = meta.series_total;
        out->points_dims = meta.points_dims;
        out->label_count = meta.label_count;
        out->slot = s;
        out->seq = meta.seq;
        out->stamp_ns = meta.stamp_ns;
        out->sample_rate = (m.kind == CALIPER_LIVE_KIND_AUDIO) ? meta.sample_rate : 0u;
    }

    Mapped* find(uint64_t key) {
        for (auto& m : maps_)
            if (m.key == key) return &m;
        return nullptr;
    }

    bool map_view(const StreamEntry& e, int fd, Mapped* m) {
        if (!view_entry_ok(e)) return false;
        std::string reason;
        caliper::device::SegmentFile file{fd};
        auto buffer = adapter_.open_segment({{}, e.segment_bytes, 0, &file, device_.get()}, reason);
        if (!buffer) return false;
        m->memory = std::move(buffer->memory);
        m->memory.read_only = true;
        m->mapping = {m->memory.owner, buffer->host_pointer};
        m->device = m->memory.kind == caliper::device::ExternalKind::HostMemory ? CALIPER_DEV_CPU : adapter_.kind();
        auto* h = static_cast<CaliperLiveSegmentHeader*>(m->mapping.get());
        if (!view_segment_ok(h, e, control_.producer_pid(), &m->layout)) return false;
        m->key = e.view_id;
        m->name = e.name;
        m->kind = e.kind;
        m->dtype = e.dtype;
        m->ndim = (int32_t)e.ndim;
        for (int i = 0; i < 4; ++i) m->shape[i] = e.shape[i];
        m->aux_count = e.aux_count;
        m->hdr = h;
        return true;
    }

    ReaderControl       control_;   // goes last, so each mapping goes before the connection
    caliper::device::DeviceAdapter& adapter_;
    std::shared_ptr<void> device_;
    uint64_t            gen_seen_ = UINT64_MAX;
    std::vector<Row>    rows_;      // the last table
    std::vector<Mapped> maps_;      // the views of it that have arrived
    bool                changed_ = false;    // rows_ or maps_ changed since the last sync()
    std::string         view_failure_;
};

// Map the control segment of an admitted connection, and check it before its first use.
// Null with *error on failure.
std::shared_ptr<void> map_control(SessionConnection& connection, std::string* error);

}  // namespace caliper_live
