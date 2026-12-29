// live_client.cpp: the CLIENT half of the live protocol (caliper/live.h), used
// by the training process through Caliper Py.
//
// A client owns one session: its token, a control segment, one segment per view, the
// socket that gives them to a viewer (live_socket.h) and a JSON record that lets the
// session list find it. No segment has a name. Its pages go with the last descriptor and
// the last mapping, also when a process of the session is killed. The table, framework
// capsules and device buffers retain the pages through the last read.
//
// Session calls run on the producer thread, and the socket has a thread of its own. The
// mutex of the client orders what both use. A call that takes or publishes a slot takes
// no mutex. Errors go to the client error slot.
#include "caliper/live.h"
#include "caliper/live_net.h"
#include "compute/device/device_adapter.h"
#include "compute/live/live_shm.h"
#include "compute/live/live_socket.h"
#include "compute/live/platform/publication.h"

static_assert(sizeof(CaliperLiveSlotMeta) == 72, "CaliperLiveSlotMeta size must match protocol v3");
static_assert(offsetof(CaliperLiveSlotMeta, sample_rate) == 68, "CaliperLiveSlotMeta::sample_rate offset");
static_assert(sizeof(CaliperLiveViewEntry) == 168, "CaliperLiveViewEntry size must match protocol v3");
static_assert(sizeof(CaliperLiveSegmentHeader) == 440, "CaliperLiveSegmentHeader size must match protocol v3");
static_assert(sizeof(CaliperLivePublish) == 56, "CaliperLivePublish size must match protocol v3");

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

using namespace caliper_live;

namespace {

template <typename R> R fail(R r, std::string why) {
    LiveError::set(std::move(why));
    return r;
}

// The mapping of a new segment of `len` bytes. `file` keeps the descriptor for the viewer.
std::shared_ptr<void> new_segment(uint64_t len, ProcessFd& file, std::string* why,
                                  caliper::device::DeviceAdapter* adapter = caliper::device::find(CALIPER_DEV_CPU),
                                  void* device = nullptr, void** native = nullptr) {
    auto refuse = [&](int code) {
        *why = "cannot allocate shm: " + call_error(code);
        file.close();
        return std::shared_ptr<void>{};
    };
    if (!mapping_length_ok(len)) return refuse(EOVERFLOW);
    file.open(new_segment_file);
    if (!file) return refuse(errno);
    caliper::device::SegmentFile lent{file.get()};
    std::string reason;
    auto segment = adapter->create_segment({{}, len, 0, &lent, device}, reason);
    if (!segment) return refuse(lent.failure ? lent.failure : EINVAL);
    if (native && segment->memory.kind == caliper::device::ExternalKind::NativeBuffer) *native = segment->data;
    return {segment->memory.owner, segment->host_pointer};
}

std::string default_token() {
    uint32_t random = 0;
    if (!token_suffix(random)) return {};
    char b[24];
    std::snprintf(b, sizeof b, "clp-%d-%06x", (int)getpid(), random);
    return b;
}

}  // namespace

struct CaliperLiveSegment {
    std::atomic<int> refs{1};
    std::string      view_name;
    std::shared_ptr<void> mapping;       // this process's mapping
    ProcessFd        file;               // what the viewer receives, closed with the view
    CaliperLiveSegmentHeader* hdr = nullptr;
    void* buffer = nullptr;  // the mapping retains this native view
    Layout           layout;
    uint32_t         kind = 0;
    uint64_t         stream_id = 0;
    int              table_index = -1;   // control-table row, -1 once removed
    uint64_t         series_first = 0, series_count = 0, appends = 0;
    uint32_t         inflight = 0;       // client-local: acquired, unpublished slots
    bool             removed = false;
};

struct CaliperLiveClient final : SessionHost {
    std::string          session;
    SessionPaths         paths;
    std::string          file;               // the record, "" without one
    SessionFile          meta;               // what the record says
    ProcessFd            token;              // the lock of the token, for the life of this client
    ProcessFd            control_file;       // what the viewer receives
    CaliperLiveControl*  ctl = nullptr;
    std::shared_ptr<void> control;
    caliper::device::DeviceAdapter* adapter = nullptr;
    std::shared_ptr<void> device;
    ProcessNamespace     process_namespace;
    // Orders the producer thread and the socket thread for the rows with their
    // descriptors, the record and the viewer words of the control. Only the producer
    // thread changes a row.
    std::mutex           mu;
    CaliperLiveSegment*  rows[CALIPER_LIVE_MAX_VIEWS] = {};
    uint64_t             next_stream_id = 1;
    std::unique_ptr<SessionServer> server;

    // A fork child keeps this object, and the fork handler closes its descriptors.
    bool owner() const {
        return token && meta.pid == (int32_t)getpid() && process_namespace.current();
    }

    ~CaliperLiveClient() override {
        // A fork worker owns only its local references. The mutex, the thread and the
        // files belong to its parent.
        if (owner()) {
            // The mark comes before the end of the connection. The viewer tells a close from a loss by it.
            if (ctl) store_release(&ctl->state, (uint32_t)CALIPER_LIVE_SESSION_CLOSED);
            server.reset();
            // The token goes last, so no other producer can own a file that this one removes.
            remove_session_files(paths);
            unlink(paths.token.c_str());
        } else if (server) {
            server->forget();
        }
        for (int i = 0; i < CALIPER_LIVE_MAX_VIEWS; ++i) release_row(i);
    }

    void release_row(int row) {
        CaliperLiveSegment* s = rows[row];
        if (!s) return;
        s->removed = true;
        s->table_index = -1;
        s->file.close();
        rows[row] = nullptr;
        caliper_live_segment_release(s);
    }

    // --- the socket thread ---
    void viewer_changed(bool attached, int32_t pid) override {
        std::lock_guard<std::mutex> lk(mu);
        if (!attached) {
            // The viewer has gone with its last read, so each slot it claimed is free.
            for (auto* s : rows) {
                if (!s) continue;
                store_seqcst(&s->hdr->viewer_prev_slot, CALIPER_LIVE_SLOT_NONE);
                store_seqcst(&s->hdr->viewer_reading_slot, CALIPER_LIVE_SLOT_NONE);
            }
            store_release(&ctl->viewer_heartbeat_ns, (uint64_t)0);
        }
        store_release(&ctl->viewer_pid, pid);
        meta.viewed = attached;
        meta.viewer_pid = pid;
        write_file();
    }
    bool lend_stream(uint64_t stream_id, const std::function<void(int)>& send) override {
        std::lock_guard<std::mutex> lk(mu);
        for (auto* s : rows) {
            if (!s || s->stream_id != stream_id) continue;
            send(s->file.get());
            return true;
        }
        return false;
    }

    // Seqlock writer over ctl->views[] (the viewer retries a torn read).
    void table_begin() {
        const uint64_t g = __atomic_load_n(&ctl->generation, __ATOMIC_RELAXED);
        __atomic_store_n(&ctl->generation, g + 1, __ATOMIC_RELAXED);   // odd
        __atomic_thread_fence(__ATOMIC_RELEASE);
    }
    void table_end() {
        const uint64_t g = __atomic_load_n(&ctl->generation, __ATOMIC_RELAXED);
        __atomic_store_n(&ctl->generation, g + 1, __ATOMIC_RELEASE);   // even
    }

    // Rewrite the record with the current views and viewer, under the mutex. A failed
    // rewrite leaves the previous record, which is still valid.
    bool write_file(std::string* why = nullptr) {
        if (file.empty()) return true;
        meta.views.clear();
        for (auto* s : rows)
            if (s) meta.views.push_back(s->view_name);
        std::string reason;
        return write_session_file(file, meta, why ? why : &reason);
    }

    // What the record says about this process. The control has the same script and time.
    void describe(const char* script) {
        meta.protocol = (int32_t)CALIPER_LIVE_PROTOCOL_VERSION;
        meta.pid = (int32_t)getpid();
        meta.proc_start_us = proc_start_us(meta.pid);
        meta.session = session;
        meta.script = std::string(script && script[0] ? script : program_name())
                          .substr(0, sizeof(CaliperLiveControl::script) - 1);
        meta.start_unix_ms = unix_ms();
    }
};

extern "C" {

const char* caliper_live_last_error(void) { return LiveError::read().c_str(); }
uint64_t caliper_live_now_ns(void) { return now_ns(); }

CaliperLiveClient* caliper_live_client_open(const CaliperLiveClientDesc* desc) {
    using D = CaliperLiveClientDesc;
    if (!desc || desc->struct_size < sizeof(D))
        return fail<CaliperLiveClient*>(nullptr, "live_client_open: null/short CaliperLiveClientDesc");
    const char* script = desc->script;
    const char* droot = desc->data_dir;
    const uint32_t cflags = desc->flags;

    std::string session = desc->session && desc->session[0] ? std::string(desc->session) : default_token();
    if (session.empty())
        return fail<CaliperLiveClient*>(nullptr, "live_client_open: cannot generate a session token");
    if (!valid_session(session.c_str()))
        return fail<CaliperLiveClient*>(nullptr,
            "live_client_open: session must be 1..20 chars of [A-Za-z0-9._-]; got '" + session + "'");

    auto owner = std::make_unique<CaliperLiveClient>();
    std::string reason;
    auto refuse = [&](const std::string& why) {
        return fail<CaliperLiveClient*>(nullptr, "live_client_open: " + why);
    };
    owner->adapter = caliper::device::local_storage(reason);
    if (!owner->adapter) return fail<CaliperLiveClient*>(nullptr, reason);
    owner->device = owner->adapter->native_device(desc->mtl_device, nullptr).handle;
    if (desc->mtl_device && !owner->device) return refuse("invalid native device");
    // A CPU publisher can start on a machine with no default graphics device.
    if (!owner->device) owner->adapter = caliper::device::find(CALIPER_DEV_CPU);
    owner->session = session;
    owner->describe(script);
    if (!owner->process_namespace.read()) return refuse(std::string("PID namespace: ") + std::strerror(errno));
    const std::string dir = sessions_dir(data_root(droot));
    if (!ensure_dir(dir)) return refuse("cannot create '" + dir + "': " + std::strerror(errno));
    owner->paths = session_paths(dir, session);
    // The token comes first and the record last. The list thus shows only a session that
    // a viewer can open, and a dead session can always be found through its token.
    if (!claim_token(owner->paths, session, owner->token, &reason)) return refuse(reason);

    auto* c = owner.get();
    c->control = new_segment(ctl_bytes(), c->control_file, &reason);
    if (!c->control) return refuse(reason);
    CaliperLiveControl* ctl = c->ctl = static_cast<CaliperLiveControl*>(c->control.get());
    std::memset(ctl, 0, (size_t)ctl_bytes());
    ctl->magic = CALIPER_LIVE_CTL_MAGIC;
    ctl->version = CALIPER_LIVE_PROTOCOL_VERSION;
    ctl->struct_size = sizeof(CaliperLiveControl);
    ctl->entry_size = sizeof(CaliperLiveViewEntry);
    ctl->max_views = CALIPER_LIVE_MAX_VIEWS;
    ctl->client_pid = c->meta.pid;
    ctl->start_unix_ms = c->meta.start_unix_ms;
    std::snprintf(ctl->session, sizeof ctl->session, "%s", session.c_str());
    std::snprintf(ctl->script, sizeof ctl->script, "%s", c->meta.script.c_str());
    store_release(&ctl->state, (uint32_t)CALIPER_LIVE_SESSION_OPEN);

    if (!(cflags & CALIPER_LIVE_CLIENT_NO_SESSION_FILE)) c->file = c->paths.record;
    c->server = SessionServer::start(*c, c->control_file.get(), c->paths.socket, &reason);
    if (!c->server) return refuse(reason);
    {
        std::lock_guard<std::mutex> lk(c->mu);
        if (!c->write_file(&reason)) return refuse(reason);
    }
    LiveError::clear();
    return owner.release();
}

const char* caliper_live_client_session(const CaliperLiveClient* c) {
    return c ? c->session.c_str() : "";
}

const char* caliper_live_client_session_file(const CaliperLiveClient* c) {
    return c ? c->file.c_str() : "";
}

int caliper_live_client_attached(const CaliperLiveClient* c) {
    if (!c) return 0;
    const uint64_t hb = load_acquire(&c->ctl->viewer_heartbeat_ns);
    if (hb == 0) return 0;
    const uint64_t now = now_ns();
    return (now < hb || now - hb < CALIPER_LIVE_ATTACH_WINDOW_NS) ? 1 : 0;
}

int caliper_live_client_viewer(const CaliperLiveClient* c, int32_t* viewer_pid, uint64_t* age_ns) {
    if (!c) return fail(0, "live_client_viewer: null client");
    const int32_t pid = load_acquire(&c->ctl->viewer_pid);
    const uint64_t hb = load_acquire(&c->ctl->viewer_heartbeat_ns);
    if (viewer_pid) *viewer_pid = pid;
    if (age_ns) {
        const uint64_t now = now_ns();
        *age_ns = hb == 0 ? UINT64_MAX : (now > hb ? now - hb : 0);
    }
    return 1;
}

CaliperLiveSegment* caliper_live_client_add_view(CaliperLiveClient* c,
                                                 const CaliperLiveViewDesc* d) {
    using R = CaliperLiveSegment*;
    using D = CaliperLiveViewDesc;
    if (!c) return fail<R>(nullptr, "live_add_view: null client");
    if (!c->owner()) return fail<R>(nullptr, "live_add_view: inherited client");
    if (!d || d->struct_size < sizeof(D))
        return fail<R>(nullptr, "live_add_view: null/short CaliperLiveViewDesc");
    if (!d->name || !d->name[0] || std::strlen(d->name) >= CALIPER_LIVE_NAME_MAX)
        return fail<R>(nullptr, "live_add_view: name must be 1..63 bytes");
    const std::string name = d->name;
    auto vfail = [&](const std::string& why) { return fail<R>(nullptr, "live_add_view('" + name + "'): " + why); };
    const uint32_t want_slots = d->slots;
    const int64_t aux_count = d->aux_count;

    auto dims_ok = [&](int64_t lo, int64_t hi) {
        for (int i = 0; i < d->ndim; ++i)
            if (d->shape[i] < lo || d->shape[i] > hi) return false;
        return true;
    };
    switch (d->kind) {
        case CALIPER_LIVE_KIND_HEATMAP:
            if (d->dtype != CALIPER_DT_F32 || d->ndim != 2) return vfail("a heatmap is a 2-D f32 (H,W)");
            if (!dims_ok(1, 16384)) return vfail("dims must be in 1..16384");
            break;
        case CALIPER_LIVE_KIND_IMAGE:
            if (d->dtype != CALIPER_DT_U8 || d->ndim != 3 || d->shape[2] != 4)
                return vfail("an image is a 3-D u8 (H,W,4) RGBA");
            if (!dims_ok(1, 16384)) return vfail("dims must be in 1..16384");
            break;
        case CALIPER_LIVE_KIND_POINTS:
            if (d->dtype != CALIPER_DT_F32 || d->ndim != 2 || d->shape[1] != 3)
                return vfail("points are a 2-D f32 (N,3) (2-D callers pad z)");
            if (d->shape[0] < 1 || d->shape[0] > (1 << 24)) return vfail("N must be in 1..16777216");
            if (aux_count != 0 && aux_count != d->shape[0]) return vfail("aux_count must be 0 or N");
            break;
        case CALIPER_LIVE_KIND_SERIES:
        case CALIPER_LIVE_KIND_HISTOGRAM:
            if (d->dtype != CALIPER_DT_F32 || d->ndim != 1)
                return vfail(d->kind == CALIPER_LIVE_KIND_SERIES ? "a series is a 1-D f32 (M,) ring"
                                                                 : "a histogram is a 1-D f32 (B,) of bin counts");
            if (d->shape[0] < 1 || d->shape[0] > (1 << 24)) return vfail("length must be in 1..16777216");
            break;
        case CALIPER_LIVE_KIND_AUDIO:
            if (d->dtype != CALIPER_DT_F32 || d->ndim != 2 ||
                d->shape[0] < 1 || d->shape[0] > (int64_t)CALIPER_NET_AUDIO_MAX_FRAMES ||
                d->shape[1] < 1 || d->shape[1] > (int64_t)CALIPER_NET_AUDIO_MAX_CHANNELS)
                return vfail("audio is a 2-D f32 (F,C) with F >= 1 and C in {1, 2}");
            if ((uint64_t)d->shape[0] > CALIPER_NET_RESOURCE_MAX_BYTES / ((uint64_t)d->shape[1] * sizeof(float)))
                return vfail("audio payload exceeds maximum byte limit");
            break;
        default:
            return vfail("unknown view kind " + std::to_string(d->kind));
    }
    if (aux_count && d->kind != CALIPER_LIVE_KIND_POINTS) return vfail("only points carry an aux region");
    const uint32_t slots = kind_slots(d->kind);
    if (want_slots && want_slots != slots)
        return vfail("a view of this kind has " + std::to_string(slots) + " slot(s), not " +
                     std::to_string(want_slots));

    int row = -1;
    for (int i = 0; i < CALIPER_LIVE_MAX_VIEWS; ++i) {
        if (c->rows[i] && c->rows[i]->view_name == name)
            return vfail("a view with this name exists (remove it first)");
        if (!c->rows[i] && row < 0) row = i;
    }
    if (row < 0) return vfail("the session already has 64 views");

    uint64_t payload = dtype_bytes(d->dtype);
    for (int i = 0; i < d->ndim; ++i) payload *= (uint64_t)d->shape[i];
    const uint64_t aux = (uint64_t)aux_count * sizeof(float);
    const bool by_step = d->kind == CALIPER_LIVE_KIND_SERIES && d->struct_size >= sizeof(CaliperLiveSeriesDesc) &&
                         reinterpret_cast<const CaliperLiveSeriesDesc*>(d)->by_step == 1;
    const Layout L = make_layout(payload, aux, slots, by_step);
    if (!L.segment_bytes) return vfail("view layout is too large");

    auto s = std::make_unique<CaliperLiveSegment>();
    s->view_name = name;
    std::string reason;
    s->mapping = new_segment(L.segment_bytes, s->file, &reason, c->adapter, c->device.get(), &s->buffer);
    if (!s->mapping) return vfail(reason);
    const uint64_t id = s->stream_id = c->next_stream_id++;

    s->layout = L;
    s->kind = d->kind;
    s->hdr = static_cast<CaliperLiveSegmentHeader*>(s->mapping.get());
    std::memset(s->hdr, 0, (size_t)L.header_bytes);   // new backing is zero-filled
    CaliperLiveSegmentHeader* h = s->hdr;
    h->magic = CALIPER_LIVE_SEG_MAGIC;
    h->version = CALIPER_LIVE_PROTOCOL_VERSION;
    h->struct_size = by_step ? sizeof(CaliperLiveSeriesHeader) : sizeof(CaliperLiveSegmentHeader);
    if (by_step) {
        auto* series = reinterpret_cast<CaliperLiveSeriesHeader*>(h);
        series->first_cut = series->pending_cut = INT64_MAX;
    }
    h->writer_pid = (int32_t)getpid();
    h->slot_count = slots;
    h->kind = d->kind;
    h->view_id = id;
    h->payload_bytes = L.payload_bytes;
    h->aux_bytes = L.aux_bytes;
    h->stats_bytes = L.stats_bytes;
    h->segment_bytes = L.segment_bytes;
    for (uint32_t i = 0; i < slots; ++i) {
        h->slot_offset[i] = L.slot_offset[i];
        h->aux_offset[i] = L.aux_offset[i];
        h->stats_offset[i] = L.stats_offset[i];
    }
    h->published_slot = CALIPER_LIVE_SLOT_NONE;
    h->viewer_prev_slot = CALIPER_LIVE_SLOT_NONE;
    store_release(&h->viewer_reading_slot, CALIPER_LIVE_SLOT_NONE);

    // The row and its descriptor become visible together, because a viewer asks for the
    // view as soon as it reads the row.
    std::lock_guard<std::mutex> lk(c->mu);
    c->table_begin();
    CaliperLiveViewEntry& e = c->ctl->views[row];
    std::memset(&e, 0, sizeof e);
    e.struct_size = sizeof(CaliperLiveViewEntry);
    e.kind = d->kind;
    e.dtype = d->dtype;
    e.ndim = (uint32_t)d->ndim;
    e.slot_count = slots;
    for (int i = 0; i < 4; ++i) e.shape[i] = i < d->ndim ? d->shape[i] : 0;
    e.view_id = id;
    e.slot_bytes = L.payload_bytes;
    e.stats_bytes = L.stats_bytes;
    e.segment_bytes = L.segment_bytes;
    e.aux_bytes = L.aux_bytes;
    e.aux_count = aux_count;
    std::snprintf(e.name, sizeof e.name, "%s", d->name);
    e.state = CALIPER_LIVE_ENTRY_ACTIVE;
    c->table_end();

    s->table_index = row;
    c->rows[row] = s.release();
    c->write_file();
    LiveError::clear();
    return c->rows[row];
}

int caliper_live_client_remove_view(CaliperLiveClient* c, CaliperLiveSegment* s) {
    if (!c || !s) return fail(0, "live_remove_view: null client/segment");
    if (!c->owner()) return fail(0, "live_remove_view: inherited client");
    const int row = s->table_index;
    if (row < 0 || row >= CALIPER_LIVE_MAX_VIEWS || c->rows[row] != s)
        return fail(0, "live_remove_view: segment is not in this session");
    std::lock_guard<std::mutex> lk(c->mu);
    c->table_begin();
    c->ctl->views[row] = {};
    c->table_end();
    c->release_row(row);
    c->write_file();
    LiveError::clear();
    return 1;
}

void caliper_live_client_close(CaliperLiveClient* c) { delete c; }

void caliper_live_segment_retain(CaliperLiveSegment* s) {
    if (s) s->refs.fetch_add(1, std::memory_order_relaxed);
}

void caliper_live_segment_release(CaliperLiveSegment* s) {
    if (s && s->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) delete s;
}

int caliper_live_segment_info(CaliperLiveSegment* s, CaliperLiveSegmentInfo* o) {
    using I = CaliperLiveSegmentInfo;
    if (!s || !o || o->struct_size < sizeof(I))
        return fail(0, "live_segment_info: null segment or null/short CaliperLiveSegmentInfo");
    const CaliperLiveSegmentHeader* h = s->hdr;
    o->mtl_buffer = s->buffer;
    o->host_ptr = s->mapping.get();
    o->segment_bytes = s->layout.segment_bytes;
    o->payload_bytes = s->layout.payload_bytes;
    o->stats_bytes = s->layout.stats_bytes;
    for (int i = 0; i < CALIPER_LIVE_SLOTS; ++i) {
        o->slot_offset[i] = s->layout.slot_offset[i];
        o->stats_offset[i] = s->layout.stats_offset[i];
    }
    o->slot_count = s->layout.slot_count;
    o->table_index = s->table_index;
    o->seq = load_acquire(&h->seq);
    o->published_slot = load_acquire(&h->published_slot);
    o->viewer_reading_slot = load_acquire(&h->viewer_reading_slot);
    o->dropped_client = load_acquire(&h->dropped_client);
    o->viewer_seq = load_acquire(&h->viewer_seq);
    o->skipped_viewer = load_acquire(&h->skipped_viewer);
    {
        o->kind = s->kind;
        o->viewer_prev_slot = load_acquire(&h->viewer_prev_slot);
        o->aux_bytes = s->layout.aux_bytes;
        for (int i = 0; i < CALIPER_LIVE_SLOTS; ++i) o->aux_offset[i] = s->layout.aux_offset[i];
    }
    return 1;
}

int caliper_live_segment_claims(CaliperLiveSegment* s, uint32_t* reading, uint32_t* prev) {
    if (!s) return fail(0, "live_claims: null segment");
    // seq_cst: pairs with the viewer's seq_cst claim (see live.h).
    if (reading) *reading = load_seqcst(&s->hdr->viewer_reading_slot);
    if (prev) *prev = load_seqcst(&s->hdr->viewer_prev_slot);
    return 1;
}

void caliper_live_segment_count_drop(CaliperLiveSegment* s) {
    if (s) fetch_add(&s->hdr->dropped_client, (uint64_t)1);
}

int caliper_live_segment_acquire(CaliperLiveSegment* s, int* busy) {
    if (busy) *busy = 0;
    if (!s || s->removed) return fail(-1, "live_acquire: segment removed");
    if (s->layout.slot_count == 1) return 0;   // SERIES: one append-only slot, never claimed
    CaliperLiveSegmentHeader* h = s->hdr;
    // seq_cst loads: pair with the viewer's seq_cst claims (see live.h). The
    // claim words are read after published_slot: the viewer moves prev before
    // reading, so a slot is never missed between the two loads.
    const uint32_t P = load_seqcst(&h->published_slot);
    const uint32_t R = load_seqcst(&h->viewer_reading_slot);
    const uint32_t R2 = load_seqcst(&h->viewer_prev_slot);
    for (int i = 0; i < CALIPER_LIVE_SLOTS; ++i) {
        const uint32_t u = (uint32_t)i;
        if (u == P || u == R || u == R2 || (s->inflight & (1u << i))) continue;
        s->inflight |= 1u << i;
        return i;
    }
    // Every candidate holds an unpublished snapshot of ours or a claim: drop
    // this one. (Overwriting an in-flight slot would be memory-safe on torch's
    // in-order stream, but under a sustained GPU backlog it starves publishing.)
    if (busy) *busy = 1;
    fetch_add(&h->dropped_client, (uint64_t)1);
    LiveError::set("live_acquire: every free slot holds an unpublished snapshot or a viewer claim (busy)");
    return -1;
}

// Keep slot zero as the original append ring. The additional arrays hold the revised line.
// The writer alone owns the circular positions. The reader can only reset the pending cut.
static bool publish_series(CaliperLiveSegment& s, const CaliperLiveSeriesPublish& p) {
    const auto* steps = p.axis.steps;
    const int64_t cut = p.axis.replace_from;
    if (!p.values || !steps || !p.count || cut < 0 || steps[0] < cut || p.count > UINT64_MAX - s.appends)
        return false;
    for (uint64_t i = 1; i < p.count; ++i)
        if (steps[i] <= steps[i - 1]) return false;

    auto* h = reinterpret_cast<CaliperLiveSeriesHeader*>(s.hdr);
    auto* bytes = static_cast<uint8_t*>(s.mapping.get());
    const uint64_t capacity = s.layout.payload_bytes / sizeof(float);
    auto* legacy = reinterpret_cast<float*>(bytes + s.layout.slot_offset[0]);
    auto* coordinates = reinterpret_cast<int64_t*>(bytes + s.layout.series_offset);
    auto* values = reinterpret_cast<float*>(coordinates + capacity);

    store_seqcst(&h->revision, uint64_t{0});
    retain_series_cut(&h->pending_cut, cut);
    store_release(&h->first_cut, std::min(load_acquire(&h->first_cut), cut));
    while (s.series_count && load_acquire(&coordinates[(s.series_first + s.series_count - 1) % capacity]) >= cut)
        --s.series_count;
    for (uint64_t i = 0; i < p.count; ++i) {
        float value = p.values[i];
        legacy[s.appends++ % capacity] = value;
        const uint64_t pos = (s.series_first + s.series_count) % capacity;
        store_release(&coordinates[pos], steps[i]);
        __atomic_store(&values[pos], &value, __ATOMIC_RELEASE);
        if (s.series_count == capacity) s.series_first = (s.series_first + 1) % capacity;
        else ++s.series_count;
    }
    store_release(&h->first, s.series_first);
    store_release(&h->count, s.series_count);
    return true;
}

static int publish_impl(CaliperLiveSegment* s, int slot, const CaliperLivePublish* m, bool need_acquired) {
    using P = CaliperLivePublish;
    if (!s || s->removed) return fail(0, "live_publish: segment removed");
    if (!m || m->struct_size < sizeof(P))
        return fail(0, "live_publish: null/short CaliperLivePublish");
    if (slot < 0 || slot >= (int)s->layout.slot_count)
        return fail(0, "live_publish: slot " + std::to_string(slot) + " out of range");
    if (need_acquired && s->layout.slot_count > 1 && !(s->inflight & (1u << slot)))
        return fail(0, "live_publish: slot " + std::to_string(slot) + " was not acquired");
    CaliperLiveSegmentHeader* h = s->hdr;
    if (s->layout.series_offset &&
        (m->struct_size < sizeof(CaliperLiveSeriesPublish) ||
         !publish_series(*s, *reinterpret_cast<const CaliperLiveSeriesPublish*>(m))))
        return fail(0, "live_publish: invalid series steps");
    const uint64_t seq = load_acquire(&h->seq) + 1;   // the client is the only writer of seq
    CaliperLiveSlotMeta& meta = h->slot[slot];
    meta.seq = seq;
    meta.stamp_ns = m->stamp_ns;
    meta.colormap = m->colormap;
    meta.flags = m->flags;
    meta.vmin = m->vmin;
    meta.vmax = m->vmax;
    meta.series_total = s->layout.series_offset ? s->appends : m->series_total;
    meta.points_dims = m->points_dims;
    meta.label_count = m->label_count;
    meta.stats_count = m->stats_count > 0
                           ? std::min<int32_t>(m->stats_count, (int32_t)(h->stats_bytes / sizeof(float)))
                           : 2;
    if (s->kind != CALIPER_LIVE_KIND_AUDIO) {
        meta.sample_rate = 0;
    } else if (meta.sample_rate < CALIPER_NET_AUDIO_MIN_RATE_HZ ||
               meta.sample_rate > CALIPER_NET_AUDIO_MAX_RATE_HZ) {
        return fail(0, "live_publish: audio slot sample_rate must be in 8000..192000");
    }
    store_seqcst(&h->published_slot, (uint32_t)slot);   // releases the meta above
    store_release(&h->stamp_ns, m->stamp_ns);
    store_release(&h->seq, seq);
    if (s->layout.series_offset)
        store_release(&reinterpret_cast<CaliperLiveSeriesHeader*>(h)->revision, seq);
    s->inflight &= ~(1u << slot);
    return 1;
}

int caliper_live_segment_publish(CaliperLiveSegment* s, int slot, const CaliperLivePublish* m) {
    return publish_impl(s, slot, m, /*need_acquired=*/true);
}

int caliper_live_segment_publish_slot(CaliperLiveSegment* s, int slot, const CaliperLivePublish* m) {
    return publish_impl(s, slot, m, /*need_acquired=*/false);
}

void caliper_live_segment_abandon(CaliperLiveSegment* s, int slot) {
    if (s && slot >= 0 && slot < (int)s->layout.slot_count) s->inflight &= ~(1u << slot);
}

int caliper_live_segment_set_audio_rate(CaliperLiveSegment* s, int slot, uint32_t sample_rate) {
    if (!s || s->removed) return fail(0, "live_set_audio_rate: segment removed");
    if (s->kind != CALIPER_LIVE_KIND_AUDIO) return fail(0, "live_set_audio_rate: view is not audio");
    if (slot < 0 || slot >= (int)s->layout.slot_count)
        return fail(0, "live_set_audio_rate: slot " + std::to_string(slot) + " out of range");
    if (sample_rate < CALIPER_NET_AUDIO_MIN_RATE_HZ || sample_rate > CALIPER_NET_AUDIO_MAX_RATE_HZ)
        return fail(0, "live_set_audio_rate: sample_rate must be in 8000..192000");
    s->hdr->slot[slot].sample_rate = sample_rate;
    return 1;
}

}  // extern "C"
