#pragma once

#include "compute/device/device_adapter.h"
#include "compute/live/audio_gate.h"
#include "caliper/live.h"
#include "caliper/live_net.h"
#include "compute/live/live_shm.h"
#include "compute/live/live_source.h"
#include "protocol/net/json.h"

#include <caliper/tensor.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace caliper_live {

// Reader and discovery code use the same test for the backing of a mapping.
bool shm_size_ok(const struct stat& st, uint64_t len);

inline std::string cstr(const char* p, size_t cap) { return std::string(p, strnlen(p, cap)); }

// Only a reader with a claim on the control can release shared slots.
// The native reader acquires the claim after the layout checks and releases
// it after its last use of the mapping.
class ShmSource : public Source {
public:
    ShmSource(std::string session, caliper::device::DeviceAdapter& adapter, std::shared_ptr<void> device)
        : session_(std::move(session)), adapter_(adapter), device_(std::move(device)) {}

    virtual bool prepare(const std::string& name, const struct stat& identity) = 0;
    virtual std::string claim(const CaliperLiveControl& ctl) = 0;

    void attach(std::shared_ptr<void> control) {
        control_ = std::move(control);
        ctl_ = static_cast<CaliperLiveControl*>(control_.get());
        pid_ = ctl_->client_pid;
        script_ = cstr(ctl_->script, sizeof ctl_->script);
        start_ms_ = ctl_->start_unix_ms;
        begin();
    }

    std::string label() const override { return session_; }
    std::string script() const override { return script_; }
    uint64_t start_unix_ms() const override { return start_ms_; }
    int32_t producer_pid() const override { return pid_; }

    bool producer_alive() override {
        if (load_acquire(&ctl_->state) == CALIPER_LIVE_SESSION_CLOSED) return false;
        return producer_present();
    }

    void heartbeat() override {
        if (!admitted()) return;
        store_release(&ctl_->viewer_pid, (int32_t)getpid());
        store_release(&ctl_->viewer_heartbeat_ns, now_ns());
    }


    bool sync(std::vector<SourceView>* views) override {
        // Seqlock read of the table: equal, even generations around the copy.
        if (!admitted()) return false;
        const uint64_t g1 = load_acquire(&ctl_->generation);
        if (g1 == gen_seen_ || (g1 & 1)) return false;
        std::vector<CaliperLiveViewEntry> table(CALIPER_LIVE_MAX_VIEWS);
        std::memcpy(table.data(), ctl_->views, sizeof(CaliperLiveViewEntry) * CALIPER_LIVE_MAX_VIEWS);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        const uint64_t g2 = __atomic_load_n(&ctl_->generation, __ATOMIC_RELAXED);
        if (g1 != g2) return false;   // torn; retry next frame
        gen_seen_ = g1;
        // A closing client clears its table AFTER storing state = CLOSED: a
        // viewer keeps what it received, so a closed session's table is ignored.
        if (load_acquire(&ctl_->state) == CALIPER_LIVE_SESSION_CLOSED) return false;

        std::vector<Mapped> next;
        for (auto& e : table) {
            if (e.state != CALIPER_LIVE_ENTRY_ACTIVE) continue;
            e.name[CALIPER_LIVE_NAME_MAX - 1] = '\0';
            e.segment[CALIPER_LIVE_SEGNAME_MAX - 1] = '\0';
            Mapped* have = find(e.view_id);
            if (have) {
                if (have->mapping) next.push_back(std::move(*have));
                continue;
            }
            Mapped m;
            if (map_view(e, &m)) next.push_back(std::move(m));
        }
        maps_ = std::move(next);   // dropped entries release their mapping and buffer

        views->clear();
        for (const auto& m : maps_) views->push_back({m.key, m.name, m.kind});
        return true;
    }

    bool take(uint64_t key, uint64_t after_seq, Snapshot* out) override {
        Mapped* m = find(key);
        if (!m || !admitted()) return false;
        if (!owns_claims_ && m->layout.slot_count != 1) return false;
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
        if (!m || m->prev == CALIPER_LIVE_SLOT_NONE || !admitted()) return;
        store_seqcst(&m->hdr->viewer_prev_slot, CALIPER_LIVE_SLOT_NONE);
        m->prev = CALIPER_LIVE_SLOT_NONE;
    }

    void unclaim(uint64_t key) override {
        if (!owns_claims_) return;  // A pending device read releases its own claim.
        Mapped* m = find(key);
        if (!m || m->layout.slot_count == 1 || !admitted()) return;
        restore(*m);
    }

    void drew(uint64_t key, uint64_t seq, uint64_t skipped) override {
        Mapped* m = find(key);
        if (!m || !admitted()) return;
        store_release(&m->hdr->viewer_seq, seq);
        if (skipped) fetch_add(&m->hdr->skipped_viewer, skipped);
    }

    uint64_t producer_dropped(uint64_t key) override {
        Mapped* m = find(key);
        return m ? load_acquire(&m->hdr->dropped_client) : 0;
    }

protected:
    virtual void begin() = 0;
    virtual bool admitted() const = 0;
    virtual bool producer_present() const = 0;
    virtual bool control_has_name() const = 0;

    void detach(bool clear_pid) {
        if (!ctl_ || !admitted()) return;
        // Give the producer every slot back and stop the heartbeat at once: its
        // attached() turns false now, not a window later.
        if (owns_claims_) {
            for (auto& m : maps_) {
                store_seqcst(&m.hdr->viewer_prev_slot, CALIPER_LIVE_SLOT_NONE);
                store_seqcst(&m.hdr->viewer_reading_slot, CALIPER_LIVE_SLOT_NONE);
            }
        }
        if (load_acquire(&ctl_->viewer_pid) == (int32_t)getpid()) {
            store_release(&ctl_->viewer_heartbeat_ns, (uint64_t)0);
            if (clear_pid) store_release(&ctl_->viewer_pid, (int32_t)0);
        }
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

    bool map_view(const CaliperLiveViewEntry& e, Mapped* m) {
        // Check the table before mapping and the immutable layout before use.
        if (e.struct_size < sizeof(CaliperLiveViewEntry) || !e.view_id || e.view_id > kMaxViewId ||
            e.segment != seg_name(session_, e.view_id))
            return false;
        const bool valid_kind =
            (e.kind >= CALIPER_LIVE_KIND_HEATMAP && e.kind <= CALIPER_LIVE_KIND_HISTOGRAM) ||
            (e.kind == CALIPER_LIVE_KIND_AUDIO && caliper_audio::enabled());
        if (!valid_kind || e.ndim < 1 || e.ndim > 4 || e.slot_count != kind_slots(e.kind))
            return false;
        switch (e.kind) {
            case CALIPER_LIVE_KIND_HEATMAP:
                if (e.dtype != CALIPER_DT_F32 || e.ndim != 2) return false;
                break;
            case CALIPER_LIVE_KIND_IMAGE:
                if (e.dtype != CALIPER_DT_U8 || e.ndim != 3 || e.shape[2] != 4) return false;
                break;
            case CALIPER_LIVE_KIND_POINTS:
                if (e.dtype != CALIPER_DT_F32 || e.ndim != 2 || e.shape[1] != 3 ||
                    (e.aux_count && e.aux_count != e.shape[0]))
                    return false;
                break;
            case CALIPER_LIVE_KIND_AUDIO:
                if (e.dtype != CALIPER_DT_F32 || e.ndim != 2 ||
                    e.shape[0] < 1 || e.shape[0] > (int64_t)CALIPER_NET_AUDIO_MAX_FRAMES ||
                    e.shape[1] < 1 || e.shape[1] > (int64_t)CALIPER_NET_AUDIO_MAX_CHANNELS ||
                    (uint64_t)e.shape[0] > CALIPER_NET_RESOURCE_MAX_BYTES / ((uint64_t)e.shape[1] * sizeof(float)))
                    return false;
                break;
            default:  // Series and histogram.
                if (e.dtype != CALIPER_DT_F32 || e.ndim != 1) return false;
                break;
        }
        if (e.kind != CALIPER_LIVE_KIND_POINTS && (e.aux_count || e.aux_bytes)) return false;
        uint64_t want = dtype_bytes(e.dtype);
        for (uint32_t i = 0; i < e.ndim; ++i) {
            if (e.shape[i] < 1 || __builtin_mul_overflow(want, (uint64_t)e.shape[i], &want))
                return false;
        }
        if (want == 0 || want != e.slot_bytes || e.aux_count < 0 ||
            (uint64_t)e.aux_count > e.aux_bytes / sizeof(float) ||
            e.segment_bytes < sizeof(CaliperLiveSegmentHeader) || e.segment_bytes % page_size())
            return false;

        const int fd = shm_open(e.segment, O_RDWR, 0);
        if (fd < 0) return false;
        std::string reason;
        caliper::device::SegmentFile file{fd};
        auto buffer = adapter_.open_segment({{}, e.segment_bytes, 0, &file, device_.get()}, reason);
        close(fd);
        if (!buffer) return false;
        m->memory = std::move(buffer->memory);
        m->memory.read_only = true;
        m->mapping = {m->memory.owner, buffer->host_pointer};
        m->device = m->memory.kind == caliper::device::ExternalKind::HostMemory ? CALIPER_DEV_CPU : adapter_.kind();
        // A new producer of the same token can link the same view name.
        if (!control_has_name()) return false;
        auto* h = static_cast<CaliperLiveSegmentHeader*>(m->mapping.get());
        CaliperLiveSegmentHeader layout{};
        layout.magic = h->magic;
        layout.version = h->version;
        layout.struct_size = h->struct_size;
        layout.slot_count = h->slot_count;
        layout.kind = h->kind;
        layout.view_id = h->view_id;
        layout.payload_bytes = h->payload_bytes;
        layout.aux_bytes = h->aux_bytes;
        layout.stats_bytes = h->stats_bytes;
        layout.segment_bytes = h->segment_bytes;
        std::copy_n(h->slot_offset, CALIPER_LIVE_SLOTS, layout.slot_offset);
        std::copy_n(h->aux_offset, CALIPER_LIVE_SLOTS, layout.aux_offset);
        std::copy_n(h->stats_offset, CALIPER_LIVE_SLOTS, layout.stats_offset);
        if (h->writer_pid != pid_ || layout.view_id != e.view_id || layout.kind != e.kind ||
            layout.slot_count != e.slot_count || layout.payload_bytes != e.slot_bytes ||
            layout.segment_bytes != e.segment_bytes || layout.stats_bytes != e.stats_bytes ||
            layout.aux_bytes != e.aux_bytes || !header_ok(&layout, e.segment_bytes, nullptr))
            return false;
        // A fresh mapping: claims a previous (dead or detached) viewer left are
        // ours to clear; nothing of ours reads this segment yet.
        store_seqcst(&h->viewer_prev_slot, CALIPER_LIVE_SLOT_NONE);
        store_seqcst(&h->viewer_reading_slot, CALIPER_LIVE_SLOT_NONE);
        m->key = e.view_id;
        m->name = e.name;
        m->kind = e.kind;
        m->dtype = e.dtype;
        m->ndim = (int32_t)e.ndim;
        for (int i = 0; i < 4; ++i) m->shape[i] = e.shape[i];
        m->aux_count = e.aux_count;
        m->layout.slot_count = layout.slot_count;
        m->layout.segment_bytes = layout.segment_bytes;
        m->layout.payload_bytes = layout.payload_bytes;
        m->layout.stats_bytes = layout.stats_bytes;
        std::copy_n(layout.slot_offset, CALIPER_LIVE_SLOTS, m->layout.slot_offset);
        std::copy_n(layout.aux_offset, CALIPER_LIVE_SLOTS, m->layout.aux_offset);
        std::copy_n(layout.stats_offset, CALIPER_LIVE_SLOTS, m->layout.stats_offset);
        m->hdr = h;
        return true;
    }

    std::string         session_;
    std::string         script_;
    uint64_t            start_ms_ = 0;
    std::shared_ptr<void> control_;
    CaliperLiveControl* ctl_ = nullptr;
    caliper::device::DeviceAdapter& adapter_;
    std::shared_ptr<void> device_;
    int32_t             pid_ = 0;
    bool owns_claims_ = true;  // Host reads return their slots when the source closes.
    uint64_t            gen_seen_ = UINT64_MAX;
    std::vector<Mapped> maps_;
};

std::unique_ptr<ShmSource> make_reader(const std::string& session, caliper::device::DeviceAdapter& adapter,
                                       std::shared_ptr<void> device);
std::unique_ptr<ShmSource> open_mapping(const std::string& session, void* native_device,
                                        std::string* error, OpenFail* why, caliper::device::DeviceAdapter* adapter);

}  // namespace caliper_live
