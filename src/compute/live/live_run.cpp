// live_run.cpp: the viewer-side shared-memory transport (a caliper_live::
// Source) and session discovery (caliper_live_list_sessions).
//
// The viewer connects to the socket of a session (live_socket.h) and maps each segment
// that the producer sends. The open connection is its claim, and its end says that the
// producer has gone. The adapter retains the published pages through the final draw.
// Only the reader thread changes a claim. An invalid layout cannot supply a snapshot.
//
// Discovery reads the session files in <root>/live. The lock of a token file is the proof
// that its producer lives. The files of a dead producer go when the list finds them.
#include "compute/live/audio_gate.h"
#include "caliper/live.h"
#include "caliper/live_net.h"
#include "compute/device/device_adapter.h"
#include "compute/live/live_shm.h"
#include "compute/live/live_socket.h"
#include "compute/live/live_source.h"
#include "protocol/net/json.h"
#ifdef __linux__
#include "compute/live/stream_slot.h"
#endif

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
#include <sys/stat.h>
#include <unistd.h>

namespace caliper_live {
namespace {

std::string cstr(const char* p, size_t cap) { return std::string(p, strnlen(p, cap)); }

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

#ifdef __linux__
// The claim of one pending stream read, on the view mapping that it reads. The
// reader moves a claim only forward, from the reading word to the previous
// word, so the claim clears the word that still holds its slot.
struct Claim {
    std::shared_ptr<Admission> admission;
    std::shared_ptr<void> mapping;
    uint32_t slot;

    ~Claim() {
        if (!admission->held()) return;
        auto* h = static_cast<CaliperLiveSegmentHeader*>(mapping.get());
        if (load_seqcst(&h->viewer_reading_slot) == slot)
            store_seqcst(&h->viewer_reading_slot, CALIPER_LIVE_SLOT_NONE);
        else if (load_seqcst(&h->viewer_prev_slot) == slot)
            store_seqcst(&h->viewer_prev_slot, CALIPER_LIVE_SLOT_NONE);
    }
};
#endif

class ShmSource final : public Source {
public:
    // `stream`: the source supplies each snapshot through read_slot().
    ShmSource(std::unique_ptr<SessionConnection> connection, std::shared_ptr<void> control,
              caliper::device::DeviceAdapter& adapter, std::shared_ptr<void> device, bool stream)
        : ctl_(static_cast<CaliperLiveControl*>(control.get())), adapter_(adapter), device_(std::move(device)),
          stream_reads_(stream) {
        admission_ = std::make_shared<Admission>(Admission{std::move(connection), std::move(control)});
        session_ = cstr(ctl_->session, sizeof ctl_->session);
        script_ = cstr(ctl_->script, sizeof ctl_->script);
        pid_ = ctl_->client_pid;
        start_ms_ = ctl_->start_unix_ms;
    }

    ~ShmSource() override {
        if (!admitted()) return;
        // Give the producer every slot back and stop the heartbeat at once. The claims
        // of a stream source belong to its pending reads (claim_slot).
        if (!stream_reads_) {
            for (auto& m : maps_) {
                store_seqcst(&m.hdr->viewer_prev_slot, CALIPER_LIVE_SLOT_NONE);
                store_seqcst(&m.hdr->viewer_reading_slot, CALIPER_LIVE_SLOT_NONE);
            }
        }
        store_release(&ctl_->viewer_heartbeat_ns, (uint64_t)0);
    }

    std::string label() const override { return session_; }
    std::string script() const override { return script_; }
    uint64_t start_unix_ms() const override { return start_ms_; }
    int32_t producer_pid() const override { return pid_; }

    bool producer_alive() override {
        receive();
        return admitted() && !admission_->connection->ended() && !closed();
    }
    // The producer stores the mark before it ends the connection.
    bool producer_lost() override { return admission_->connection->ended() && !closed(); }

    void heartbeat() override {
        if (admitted()) store_release(&ctl_->viewer_heartbeat_ns, now_ns());
    }

#ifdef __linux__
    std::unique_ptr<Read> read_slot(uint64_t key, uint64_t after, void* stream,
                                    const StreamSubmit& submit, std::string* error) override {
        std::string reason;
        auto& message = error ? *error : reason;
        message.clear();
        if (!stream_reads_ || !stream || !submit) {
            message = "A shared read requires an ordered stream and a callback.";
            return {};
        }
        StreamSlot slot;
        auto claim = claim_slot(key, after, &slot, &message);
        if (!claim) return {};
        // Publication already proves the write. The completion event protects
        // both the slot and the connection, even after the source closes.
        caliper::device::Segment segment{};
        segment.memory = slot.snapshot.memory;
        segment.memory.owner = std::move(claim);
        segment.data = segment.host_pointer = segment.memory.handle;
        segment.bytes = slot.segment_bytes;
        return adapter_.read(segment, {{}, stream, [&](const auto& input, void* queue) {
            slot.device = input.index;
            return submit(slot, queue);
        }, [admission = admission_] { return admission->held(); }}, message);
    }

    std::unique_ptr<Claim> claim_slot(uint64_t key, uint64_t after_seq, StreamSlot* out, std::string* error) {
        auto fail = [&](const char* reason) -> std::unique_ptr<Claim> {
            if (error) *error = reason;
            return {};
        };
        Mapped* m = find(key);
        if (!stream_reads_ || !m || m->layout.slot_count == 1) return fail("This view cannot supply a stream slot.");
        if (!admitted()) return fail("The stream source lost its connection.");
        auto* h = m->hdr;
        const uint32_t s = load_seqcst(&h->published_slot);
        const uint32_t old = load_seqcst(&h->viewer_reading_slot);
        const uint32_t prev = load_seqcst(&h->viewer_prev_slot);
        if (s == CALIPER_LIVE_SLOT_NONE) return {};
        if (s >= m->layout.slot_count) return fail("Invalid published stream slot.");
        // A held slot has stable metadata. A poll of the current frame needs
        // no new claim, even while its predecessor is still on display.
        const bool held = s == old || s == prev;
        if (held && h->slot[s].seq <= after_seq) return {};
        if (old != CALIPER_LIVE_SLOT_NONE && prev != CALIPER_LIVE_SLOT_NONE)
            return fail(caliper_live::kClaimsBusy);
        if (held) return fail("The published stream slot already has a reader claim.");

        std::unique_ptr<Claim> claim(new Claim{admission_, m->mapping, s});
        // Writers load reading before previous. Never reverse this transfer,
        // even when a concurrent publish invalidates the provisional claim.
        if (old != CALIPER_LIVE_SLOT_NONE) store_seqcst(&h->viewer_prev_slot, old);
        store_seqcst(&h->viewer_reading_slot, s);
        if (load_seqcst(&h->published_slot) != s) return {};  // Lost the publication race. Retry next poll.
        const CaliperLiveSlotMeta meta = h->slot[s];
        if (m->kind == CALIPER_LIVE_KIND_POINTS &&
            ((meta.points_dims != 2 && meta.points_dims != 3) || meta.label_count < 0 ||
             (meta.label_count && !m->aux_count))) return fail("Invalid stream point metadata.");
        if (meta.stats_count < 0 || (uint64_t)meta.stats_count > m->layout.stats_bytes / sizeof(float))
            return fail("Invalid stream slot statistics.");
        if (meta.seq <= after_seq) return {};

        // header_ok checked all regions together against the backed mapping.
        // Only the claimed metadata can narrow the meaningful stats extent.
        out->key = key;
        fill(*m, s, meta, &out->snapshot);
        const auto& snap = out->snapshot;
        const auto* base = static_cast<const uint8_t*>(snap.host_base);
        out->segment_bytes = m->layout.segment_bytes;
        out->payload = {base + snap.byte_offset, m->layout.payload_bytes};
        if (snap.aux_count) out->aux = {base + snap.aux_offset, (size_t)snap.aux_count * sizeof(float)};
        out->stats = {snap.stats, (size_t)snap.stats_count * sizeof(float)};
        return claim;
    }
#endif

    bool sync(std::vector<SourceView>* views) override {
        if (!admitted()) return false;
        receive();
        read_table();
        for (auto& row : rows_) {
            if (row.asked || admission_->connection->open_requests() == CALIPER_LIVE_MAX_VIEWS) continue;
            row.asked = true;
            admission_->connection->request(row.entry.view_id);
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
        if (!m || !admitted()) return false;
        // A stream source claims a snapshot slot only for a read (read_slot).
        if (stream_reads_ && m->layout.slot_count != 1) return false;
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
        if (stream_reads_) return;   // each pending read releases its own claim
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

private:
    // The viewer words of the session belong to the source that has the connection.
    // A fork child has the object but not the connection.
    bool admitted() const { return admission_->held(); }
    bool closed() const { return load_acquire(&ctl_->state) == CALIPER_LIVE_SESSION_CLOSED; }

    // One view of the table. Its segment arrives after the request for it.
    struct Row {
        CaliperLiveViewEntry entry;
        bool asked = false;
    };

    // Seqlock read of the table: equal, even generations around the copy. The next call
    // reads a torn table again.
    void read_table() {
        const uint64_t g1 = load_acquire(&ctl_->generation);
        if (g1 == gen_seen_ || (g1 & 1)) return;
        std::vector<CaliperLiveViewEntry> table(ctl_->views, ctl_->views + CALIPER_LIVE_MAX_VIEWS);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&ctl_->generation, __ATOMIC_RELAXED) != g1) return;
        gen_seen_ = g1;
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
        admission_->connection->receive([&](uint64_t view_id, int file, const std::string& reason) {
            const auto row = std::find_if(rows_.begin(), rows_.end(),
                                          [&](const Row& r) { return r.entry.view_id == view_id; });
            if (row == rows_.end() || find(view_id)) return;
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

    bool map_view(const CaliperLiveViewEntry& e, int fd, Mapped* m) {
        // Check the table before mapping and the immutable layout before use.
        if (e.struct_size < sizeof(CaliperLiveViewEntry) || !e.view_id) return false;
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

        std::string reason;
        caliper::device::SegmentFile file{fd};
        auto buffer = adapter_.open_segment({{}, e.segment_bytes, 0, &file, device_.get()}, reason);
        if (!buffer) return false;
        m->memory = std::move(buffer->memory);
        m->memory.read_only = true;
        m->mapping = {m->memory.owner, buffer->host_pointer};
        m->device = m->memory.kind == caliper::device::ExternalKind::HostMemory ? CALIPER_DEV_CPU : adapter_.kind();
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

    std::shared_ptr<Admission> admission_;   // shared with pending stream reads
    CaliperLiveControl* ctl_;
    caliper::device::DeviceAdapter& adapter_;
    std::shared_ptr<void> device_;
    const bool          stream_reads_;
    std::string         session_;
    std::string         script_;
    int32_t             pid_ = 0;
    uint64_t            start_ms_ = 0;
    uint64_t            gen_seen_ = UINT64_MAX;
    std::vector<Row>    rows_;      // the last table
    std::vector<Mapped> maps_;      // the views of it that have arrived
    bool                changed_ = false;    // rows_ or maps_ changed since the last sync()
    std::string         view_failure_;
};

// --- discovery -------------------------------------------------------------------

// A session of protocol version 2 has no token file. Its record names the segments that a
// viewer of that version removes, so this version never changes such a record.
#ifdef __APPLE__
bool version_2_runs(const std::string&, const SessionFile& f) {
    if (!pid_alive(f.pid)) return false;
    const uint64_t now = proc_start_us(f.pid);
    return !f.proc_start_us || !now || now == f.proc_start_us;
}
#else
// Its producer holds a lock on the record.
bool version_2_runs(const std::string& path, const SessionFile&) { return lock_state(path) == LockState::Held; }
#endif

bool ends_with(const std::string& s, const std::string& tail) {
    return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

// Remove the files of a producer that died. The list runs on the frame thread, so it
// leaves them to the next call when another process has the folder lock.
void clean_session(const SessionPaths& paths) {
    const SessionDirectoryLock lock(paths.token, /*wait=*/false);
    // The owner can have changed since the first look. No new owner comes under this lock.
    if (!lock || lock_state(paths.token) != LockState::Free) return;
    remove_session_files(paths);
    unlink(paths.token.c_str());
}

// Map the control segment of an admitted connection.
std::unique_ptr<Source> open_source(std::unique_ptr<SessionConnection> connection, void* native_device,
                                    caliper::device::DeviceAdapter* adapter, bool stream, std::string* err) {
    // A graphics import requires the viewer's own device, even on a multi-device host.
    if (caliper::device::description(adapter->kind())->supports(caliper::device::Export::NativeBuffer) &&
        !native_device) {
        *err = "no renderer device";
        return {};
    }
    const uint64_t len = ctl_bytes();
    std::string reason;
    caliper::device::SegmentFile file{connection->control()};
    auto segment = caliper::device::find(CALIPER_DEV_CPU)->open_segment({{}, len, 0, &file}, reason);
    connection->close_control();
    if (!segment) {
        *err = "control backing: " + reason;
        return {};
    }
    auto control = std::move(segment->memory.owner);
    const auto* ctl = static_cast<const CaliperLiveControl*>(control.get());
    // The connection already gave the version.
    if (ctl->magic != CALIPER_LIVE_CTL_MAGIC || ctl->version != CALIPER_LIVE_PROTOCOL_VERSION ||
        ctl->struct_size < sizeof(CaliperLiveControl) || ctl->entry_size != sizeof(CaliperLiveViewEntry) ||
        ctl->max_views != CALIPER_LIVE_MAX_VIEWS || ctl->client_pid <= 0 ||
        cstr(ctl->session, sizeof ctl->session) != connection->session()) {
        *err = "session '" + connection->session() + "': control layout mismatch";
        return {};
    }
    auto device = adapter->native_device(native_device, nullptr).handle;
    return std::make_unique<ShmSource>(std::move(connection), std::move(control), *adapter, std::move(device), stream);
}

}  // namespace

std::unique_ptr<Source> open_shm_source(std::unique_ptr<SessionConnection> connection, void* device,
                                        std::string* error) {
    auto* adapter = caliper::device::local_storage(*error);
    return adapter ? open_source(std::move(connection), device, adapter, false, error) : nullptr;
}

#ifdef __linux__
std::unique_ptr<Source> open_stream_source(std::unique_ptr<SessionConnection> connection, std::string* error) {
    auto* adapter = caliper::device::select(caliper::device::Export::Stream, *error);
    return adapter ? open_source(std::move(connection), nullptr, adapter, true, error) : nullptr;
}
#endif

bool list_sessions(const std::string& root, std::vector<SessionEntry>* out, std::string* err) {
    out->clear();
    const std::string dir = sessions_dir(root);
    DIR* d = opendir(dir.c_str());
    if (!d) {
        if (errno == ENOENT) return true;   // nobody ever opened a session here
        if (err) *err = "opendir('" + dir + "'): " + std::strerror(errno);
        return false;
    }
    std::vector<std::string> names;
    while (dirent* de = readdir(d)) names.emplace_back(de->d_name);
    closedir(d);
    const std::string new_token = std::string(kTokenSuffix) + kNewSuffix;
    for (const auto& n : names) {
        std::string path = dir + "/" + n;
        SessionFile f;
        if (n.compare(0, std::strlen(kSessionPrefix), kSessionPrefix) != 0) continue;
        if (ends_with(n, new_token)) {
            // A producer makes this file under the folder lock, so an owner that is gone left it.
            const SessionDirectoryLock lock(path, /*wait=*/false);
            if (lock) unlink(path.c_str());
            continue;
        }
        if (ends_with(n, kTokenSuffix)) {
            const std::string stem = path.substr(0, path.size() - std::strlen(kTokenSuffix));
            const SessionPaths paths{path, stem + ".sock", stem + kRecordSuffix};
            const LockState owner = lock_state(path);
            if (owner == LockState::Free) clean_session(paths);
            // A session can have no record, and the list then does not show it.
            if (owner != LockState::Held || !read_session_file(paths.record, &f)) continue;
            path = paths.record;
        } else if (!ends_with(n, kRecordSuffix) || !read_session_file(path, &f) || f.protocol >= 3 ||
                   !version_2_runs(path, f)) {
            continue;
        }
        SessionEntry e;
        e.path = path;
        e.session = f.session;
        e.script = f.script;
        e.pid = f.pid;
        e.protocol = f.protocol;
        e.start_unix_ms = f.start_unix_ms;
        e.view_count = (int32_t)f.views.size();
        e.views = f.views;
        e.viewed = f.viewed;
        e.viewer_pid = f.viewer_pid;
        out->push_back(std::move(e));
    }
    std::sort(out->begin(), out->end(), [](const SessionEntry& a, const SessionEntry& b) {
        return a.start_unix_ms != b.start_unix_ms ? a.start_unix_ms > b.start_unix_ms : a.pid > b.pid;
    });
    return true;
}

namespace {

struct StreamHost {
    std::string name;
#ifdef __linux__
    uint64_t net_ns = 0;
#endif
};

// Read an owner-only regular file. The open descriptor stays tied to the
// record across replacement and until any cleanup finishes.
bool read_stream_file(int directory, const std::string& name, const std::string& path,
                      const StreamHost& host, bool temporary, SessionEntry* e) {
    auto private_record = [](const struct stat& st) {
        constexpr off_t kMaxBytes = 64 * 1024;
        return S_ISREG(st.st_mode) && st.st_uid == getuid() && (st.st_mode & 077) == 0 &&
               st.st_size > 0 && st.st_size <= kMaxBytes;
    };
    struct stat ls{};
    if (fstatat(directory, name.c_str(), &ls, AT_SYMLINK_NOFOLLOW) != 0 || !private_record(ls))
        return false;
    const int flags = O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC;
#ifdef __linux__
    const ProcessFd record([&] {
        // Exclusive flock needs write access on some file systems.
        const int fd = openat(directory, name.c_str(), O_RDWR | flags);
        if (fd < 0 && (errno == EACCES || errno == EROFS))
            return openat(directory, name.c_str(), O_RDONLY | flags);
        return fd;
    });
    const int fd = record.get();
#else
    (void)temporary;
    const int fd = openat(directory, name.c_str(), O_RDONLY | flags);
#endif
    if (fd < 0) return false;
    struct stat st{};
    const bool valid = fstat(fd, &st) == 0 && same_file(ls, st) && private_record(st);
    std::string text(valid ? (size_t)st.st_size : 0, '\0');
    size_t offset = 0;
    while (offset < text.size()) {
        const ssize_t n = read(fd, text.data() + offset, text.size() - offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        offset += (size_t)n;
    }
#ifndef __linux__
    close(fd);
#endif
    if (!valid || offset != text.size()) return false;
    caliper_net::Json j;
    std::string err;
    if (!caliper_net::Json::parse(text.data(), text.size(), &j, &err) || !j.is_object()) return false;
    auto str = [&](const char* k) -> std::string {
        const caliper_net::Json* v = j.find(k);
        return v && v->is_string() ? v->as_string() : std::string();
    };
    auto u64 = [&](const char* k) -> uint64_t {
        const caliper_net::Json* v = j.find(k);
        uint64_t x = 0;
        return v && v->get_u64(&x) ? x : 0;
    };
#ifdef __linux__
    // Version 1 has no owner lock. Keep those files because there is no proof
    // that their producer has exited, and omit them from discovery.
    if (u64("version") != 2) return false;
#else
    if (u64("version") != 1) return false;
#endif
    const uint64_t pid = u64("pid"), port = u64("port");
    const std::string url = str("stream_url");
    const std::string session = str("session");
    if (pid == 0 || pid > INT32_MAX || port == 0 || port > 65535 || session.empty() || session.size() > 128) return false;
    // Written on this machine: a data folder shared with another machine
    // holds its files too, whose pids and ports mean nothing here.
    if (str("host") != host.name) return false;
#ifdef __linux__
    // The hostname alone cannot identify the kernel or its loopback network.
    // Skip records from a different boot or network before any cleanup.
    if (boot_id().empty() || str("boot_id") != boot_id() || !host.net_ns || u64("net_ns") != host.net_ns)
        return false;
#endif
    // A stream on loopback at its own port, nothing else: the token is only
    // ever sent to 127.0.0.1.
    const std::string want = "ws://127.0.0.1:" + std::to_string(port) + "/v3/stream?token=";
    if (url.compare(0, want.size(), want) != 0 || url.size() == want.size() ||
        url.find_first_of("&#/ ", want.size()) != std::string::npos)
        return false;
    const uint64_t start_ms = u64("start_unix_ms");
    struct stat current{};
#ifdef __linux__
    // The writer locks each inode before it writes the record. Hold a cleanup
    // lock until unlink and recheck the name against the opened inode. A
    // writer can replace only its own, still-locked publication.
    int rc;
    do { rc = flock(fd, LOCK_EX | LOCK_NB); } while (rc < 0 && errno == EINTR);
    const bool live = rc < 0 && errno == EWOULDBLOCK;
    if (rc < 0 && !live) return false;
    if (fstatat(directory, name.c_str(), &current, AT_SYMLINK_NOFOLLOW) != 0 || !same_file(st, current))
        return false;
    if (rc == 0) unlinkat(directory, name.c_str(), 0);
    if (!live || temporary) return false;
#else
    // A process on this host must have started before it wrote the record.
    const uint64_t proc_us = proc_start_us((int32_t)pid);
    if (!pid_alive((int32_t)pid) || (proc_us && start_ms && proc_us > start_ms * 1000ull + 1000000ull)) {
        if (fstatat(directory, name.c_str(), &current, AT_SYMLINK_NOFOLLOW) == 0 && same_file(st, current))
            unlinkat(directory, name.c_str(), 0);
        return false;
    }
#endif
    e->path = path;
    e->session = session;
    e->script = str("script");
    e->pid = (int32_t)pid;
    e->protocol = (int32_t)CALIPER_LIVE_PROTOCOL_VERSION;
    e->start_unix_ms = start_ms;
    e->stream_url = url;
    const caliper_net::Json* c = j.find("control");
    e->control = c && c->is_bool() && c->as_bool();
    if (const caliper_net::Json* v = j.find("views"); v && v->is_array())
        for (const caliper_net::Json& x : v->items())
            if (x.is_string() && e->views.size() < 256) e->views.push_back(x.as_string());
    e->view_count = (int32_t)e->views.size();
    return true;
}

}  // namespace

bool list_streams(const std::string& root, std::vector<SessionEntry>* out, std::string* err) {
    out->clear();
    const std::string dir = streams_dir(root);
    DIR* d = opendir(dir.c_str());
    if (!d) {
        if (errno == ENOENT) return true;   // no script has served here
        if (err) *err = "opendir('" + dir + "'): " + std::strerror(errno);
        return false;
    }
    std::vector<std::string> names;
    while (dirent* de = readdir(d)) names.emplace_back(de->d_name);
    const int directory = dirfd(d);
    char host_buf[256] = {0};
    gethostname(host_buf, sizeof host_buf - 1);
    StreamHost host{host_buf};
#ifdef __linux__
    struct stat net{};
    if (stat("/proc/thread-self/ns/net", &net) == 0) host.net_ns = net.st_ino;
#endif
    for (const auto& n : names) {
#ifdef __linux__
        constexpr std::string_view kTempMarker = ".tmp.v2.";
        const size_t tmp = n.rfind(kTempMarker);
        const bool temporary = tmp != std::string::npos && tmp + kTempMarker.size() + 16 == n.size() &&
            n.find_first_not_of("0123456789abcdef", tmp + kTempMarker.size()) == std::string::npos;
#else
        constexpr bool temporary = false;
        const size_t tmp = n.find(".json.tmp.");
        if (tmp != std::string::npos) {
            const int32_t writer = (int32_t)std::atoi(n.c_str() + tmp + 10);
            struct stat st{};
            if (!pid_alive(writer) && fstatat(directory, n.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0 && st.st_uid == getuid())
                unlinkat(directory, n.c_str(), 0);
            continue;
        }
#endif
        if (!temporary && (n.size() < 6 || n.compare(n.size() - 5, 5, ".json") != 0)) continue;
        SessionEntry e;
        if (read_stream_file(directory, n, dir + "/" + n, host, temporary, &e)) out->push_back(std::move(e));
    }
    closedir(d);
    std::sort(out->begin(), out->end(), [](const SessionEntry& a, const SessionEntry& b) {
        return a.start_unix_ms != b.start_unix_ms ? a.start_unix_ms > b.start_unix_ms : a.pid > b.pid;
    });
    return true;
}

}  // namespace caliper_live

// ---------------------------------------------------------------------------
// C ABI: discovery
// ---------------------------------------------------------------------------
extern "C" const char* caliper_live_data_root(void) {
    static thread_local std::string s;
    s = caliper_live::data_root(nullptr);
    return s.c_str();
}

extern "C" int caliper_live_list_sessions_in(const char* root, CaliperLiveSessionInfo* out, int cap) {
    using namespace caliper_live;
    if (cap < 0 || (cap > 0 && !out)) {
        live_err() = "live_list_sessions: null out with cap > 0";
        return -1;
    }
    for (int i = 0; i < cap; ++i)
        if (out[i].struct_size < sizeof(CaliperLiveSessionInfo)) {
            live_err() = "live_list_sessions: short CaliperLiveSessionInfo";
            return -1;
        }
    std::vector<SessionEntry> v;
    std::string err;
    if (!list_sessions(caliper_live::data_root(root), &v, &err)) {
        live_err() = "live_list_sessions: " + err;
        return -1;
    }
    for (int i = 0; i < cap && i < (int)v.size(); ++i) {
        const SessionEntry& e = v[(size_t)i];
        CaliperLiveSessionInfo& o = out[i];
        const size_t sz = o.struct_size;
        o = CaliperLiveSessionInfo{};
        o.struct_size = sz;
        o.pid = e.pid;
        o.alive = 1;
        o.view_count = e.view_count;
        o.protocol = e.protocol;
        o.start_unix_ms = e.start_unix_ms;
        o.viewer_pid = e.viewer_pid;
        o.compatible = e.protocol == (int32_t)CALIPER_LIVE_PROTOCOL_VERSION ? 1 : 0;
        std::snprintf(o.session, sizeof o.session, "%s", e.session.c_str());
        std::snprintf(o.script, sizeof o.script, "%s", e.script.c_str());
        std::snprintf(o.path, sizeof o.path, "%s", e.path.c_str());
    }
    live_err().clear();
    return (int)v.size();
}

extern "C" int caliper_live_list_sessions(CaliperLiveSessionInfo* out, int cap) {
    return caliper_live_list_sessions_in(nullptr, out, cap);
}
