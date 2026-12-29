// The local live session of the sender. The common producer in src/compute/live owns
// the session, and this file prepares the snapshots for its slots.
#include "local_shm.h"

#include <stdexcept>

#include "compute/live/live_shm.h"
#include "compute/device/device_adapter.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

namespace caliper::detail {

namespace {

// The time between two completion polls while a write is pending. It is the
// interval of the Python publisher: the default of Publisher.__init__ in
// sdk/python/caliper/_ring.py (0.002 s).
constexpr std::chrono::milliseconds kCompletionPoll{2};

// One segment generation of a stream view and its pending writes, oldest first.
// Each entry holds one acquired slot, so the slot count bounds the list.
struct Ring {
    std::shared_ptr<CaliperLiveSegment> segment;
    std::deque<std::shared_ptr<StreamReservation>> pending;
    uint64_t epoch = 0;    // The current view epoch of the session.
    bool current = true;   // False after removal, replacement or close.
    bool listed = false;   // In Impl::busy.
};

struct View {
    CaliperLiveSegment* segment = nullptr;  // Borrowed from the client.
    CaliperLiveSegmentInfo info{};
    int ordinal = -1;
    std::vector<int64_t> shape;
    uint64_t total = 0;
    std::vector<int64_t> steps;
    std::vector<float> samples;
    int64_t cut = INT64_MAX;
    std::shared_ptr<Ring> ring;  // Only for a stream view.
};

CaliperLivePublish metadata(const PreparedSnapshot& snap, uint64_t stamp_ns) {
    CaliperLivePublish m{};
    m.struct_size = sizeof m;
    m.stamp_ns = stamp_ns;
    m.colormap = static_cast<int32_t>(snap.colormap);
    m.flags = static_cast<uint32_t>(snap.flags);
    m.vmin = static_cast<float>(snap.vmin);
    m.vmax = static_cast<float>(snap.vmax);
    m.points_dims = static_cast<int32_t>(snap.points_dims.value_or(0));
    m.label_count = static_cast<int32_t>(snap.label_count.value_or(0));
    m.stats_count = static_cast<int32_t>(snap.stats.size());
    return m;
}

}  // namespace

// The reservation exists before the first kernel. The work keeps the inputs,
// the frozen observations and the slot aliases until the device completes.
struct StreamReservation {
    std::weak_ptr<Ring> ring;
    std::unique_ptr<StreamWrite> work;
    StreamSlot dst;
    CaliperLivePublish meta{};
    int slot = -1;
    uint64_t generation = 0;
    uint64_t epoch = 0;
    bool written = false;  // enqueue() returned or threw.
    bool failed = false;   // enqueue() threw. The slot is never published.
    Completion status = Completion::Pending;
};

struct LocalShmClient::Impl {
    // Lock order: the session mutex, then this mutex. The worker takes only
    // this mutex. No holder of either mutex waits for a stream or an event.
    mutable std::mutex mu;
    CaliperLiveClient* client = nullptr;
    std::string data_dir;
    std::map<std::string, View> views;
    uint64_t generation = 0;  // open() and close() change it.

    std::vector<std::shared_ptr<Ring>> busy;  // The rings with a pending write.
    std::condition_variable wake;             // For the worker.
    std::condition_variable idle;             // For shutdown: busy is empty.
    std::thread worker;
    bool stopping = false;

    // Shutdown is the only blocking wait for the device. It holds no lock while
    // the worker retires the last writes, as Publisher.stop() does in Python.
    ~Impl() {
        if (!worker.joinable()) return;
        {
            std::unique_lock<std::mutex> lock(mu);
            idle.wait(lock, [&] { return busy.empty(); });
            stopping = true;
        }
        wake.notify_one();
        worker.join();
    }

    // Query, never wait. Retire the completed entries at the front of each
    // ring in order. The newest of them is published when it did not fail and
    // its generation and epoch are current. The others give their slots back.
    // An entry of one ring never delays another ring.
    void poll(std::vector<std::shared_ptr<StreamReservation>>& retired, std::vector<std::unique_ptr<StreamWrite>>& done) {
        for (size_t r = 0; r < busy.size();) {
            auto& ring = *busy[r];
            auto* segment = ring.segment.get();
            // Release the inputs of each completed write, also behind a held one.
            for (auto& p : ring.pending) {
                if (p->status != Completion::Pending || !p->written) continue;
                p->status = p->work->query();
                if (p->status == Completion::Unknown) {
                    // No completion proof. The device can still use the inputs
                    // and the slot, so neither returns, even at shutdown.
                    (void)p->work.release();
                    caliper_live_segment_retain(segment);
                } else if (p->status != Completion::Pending) {
                    done.push_back(std::move(p->work));
                }
            }
            std::shared_ptr<StreamReservation> newest;
            while (!ring.pending.empty() && ring.pending.front()->status != Completion::Pending) {
                auto p = std::move(ring.pending.front());
                ring.pending.pop_front();
                const bool valid = p->status == Completion::Ready && !p->failed && ring.current &&
                                   p->generation == generation && p->epoch == ring.epoch;
                if (valid) {
                    if (newest) caliper_live_segment_abandon(segment, newest->slot);
                    newest = p;
                } else if (p->status != Completion::Unknown) {
                    caliper_live_segment_abandon(segment, p->slot);
                }
                retired.push_back(std::move(p));
            }
            // A2 rejects publication on a removed segment.
            if (newest && !caliper_live_segment_publish(segment, newest->slot, &newest->meta))
                caliper_live_segment_abandon(segment, newest->slot);
            if (ring.pending.empty()) {
                ring.listed = false;
                busy.erase(busy.begin() + static_cast<std::ptrdiff_t>(r));
            } else {
                ++r;
            }
        }
    }

    // The worker takes only this mutex. It destroys the retired entries and
    // their tensors after it releases the mutex.
    void complete() {
        std::unique_lock<std::mutex> lock(mu);
        for (;;) {
            if (busy.empty()) {
                idle.notify_all();
                if (stopping) return;
                wake.wait(lock);
                continue;
            }
            std::vector<std::shared_ptr<StreamReservation>> retired;
            std::vector<std::unique_ptr<StreamWrite>> done;
            poll(retired, done);
            lock.unlock();
            done.clear();
            retired.clear();
            lock.lock();
            if (!busy.empty()) wake.wait_for(lock, kCompletionPoll);
        }
    }

    void retire(View& v) {
        if (v.ring) v.ring->current = false;
    }

    void clear() {
        ++generation;
        for (auto& [name, v] : views) retire(v);
        views.clear();
        caliper_live_client_close(client);
        client = nullptr;
    }

    bool stream_ready(Device device) const {
        if (!client) return false;
        // The registry assigns the same values to both SDKs. Lookup also
        // rejects a kind without a compiled adapter on this platform.
        auto* adapter = caliper::device::find(static_cast<CaliperDeviceKind>(device.type));
        if (!adapter) return false;
        const auto caps = adapter->capabilities(device.index);
        return caps.shared_segments && caps.stream_ordered;
    }

    View* view(const std::string& name, const PreparedSnapshot& snap, int ordinal = -1, bool by_step = false) {
        if (!client || snap.shape.empty() || snap.shape.size() > 4 ||
            name.find('\0') != std::string::npos) return nullptr;
        CaliperLiveSeriesDesc desc{};
        auto& d = desc.base;
        d.struct_size = by_step ? sizeof desc : sizeof d;
        desc.by_step = by_step;
        d.name = name.c_str();
        d.kind = static_cast<uint32_t>(snap.kind);
        d.dtype = snap.dtype == CALIPER_NET_DTYPE_U8 ? CALIPER_DT_U8 : CALIPER_DT_F32;
        d.ndim = static_cast<int32_t>(snap.shape.size());
        std::copy(snap.shape.begin(), snap.shape.end(), d.shape);
        if (d.kind == CALIPER_LIVE_KIND_POINTS) {
            d.shape[1] = 3;
            if (snap.has_aux) d.aux_count = d.shape[0];
        }
        auto it = views.find(name);
        if (it != views.end()) {
            auto& v = it->second;
            if (v.ordinal == ordinal && v.info.kind == d.kind && v.shape == snap.shape &&
                (v.info.aux_bytes != 0) == snap.has_aux)
                return &it->second;
            retire(v);
            caliper_live_client_remove_view(client, v.segment);
            views.erase(it);
        }

        View v;
        v.shape = snap.shape;
        v.segment = caliper_live_client_add_view(client, &d);
        if (!v.segment) return nullptr;
        v.info.struct_size = sizeof v.info;
        if (!caliper_live_segment_info(v.segment, &v.info) ||
            !caliper_live::header_ok(static_cast<CaliperLiveSegmentHeader*>(v.info.host_ptr),
                                     v.info.segment_bytes, nullptr)) {
            caliper_live_client_remove_view(client, v.segment);
            return nullptr;
        }
        v.ordinal = ordinal;
        if (ordinal >= 0) {
            // A2 reserves the complete backing before mmap. Fault in only the
            // data pages, once per generation, before the first stream write.
            auto* base = static_cast<volatile uint8_t*>(v.info.host_ptr);
            for (auto off = v.info.slot_offset[0]; off < v.info.segment_bytes; off += caliper_live::page_size())
                base[off] = 0;
            // The ring keeps the mapping while a write is pending, also after
            // the client removes the view or closes.
            v.ring = std::make_shared<Ring>();
            caliper_live_segment_retain(v.segment);
            v.ring->segment.reset(v.segment, caliper_live_segment_release);
        }
        return &views.emplace(name, std::move(v)).first->second;
    }
};

void LocalShmClient::permit_captures(Device device) {
    if (auto* adapter = caliper::device::find(static_cast<CaliperDeviceKind>(device.type))) adapter->permit_captures();
}

bool LocalShmClient::stream_ready(Device device) const {
    std::lock_guard<std::mutex> lock(impl_->mu);
    return impl_->stream_ready(device);
}

StreamTicket LocalShmClient::reserve(const std::string& name, const StreamPlan& plan, Device device,
                                   uint64_t stamp_ns, uint64_t epoch) {
    StreamTicket ticket;
    auto p = std::make_shared<StreamReservation>();
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->stream_ready(device)) return ticket;
    auto* v = impl_->view(name, plan.meta, device.index);
    if (!v) return ticket;
    const auto& i = v->info;
    // SegmentInfo comes from the checked, private A2 layout. Only the
    // meaningful stats prefix becomes an alias.
    if (plan.meta.stats.size() > i.stats_bytes / sizeof(float))
        throw std::runtime_error("stream stats exceed the live slot");
    auto& ring = *v->ring;
    ring.epoch = epoch;
    // Allocate the list entry and the worker before the slot is acquired.
    ring.pending.emplace_back();
    try {
        if (!ring.listed) impl_->busy.push_back(v->ring);
        if (!impl_->worker.joinable())
            impl_->worker = std::thread([impl = impl_.get(), device] {
                permit_captures(device);
                impl->complete();
            });
    } catch (...) {
        ring.pending.pop_back();
        if (!ring.listed && !impl_->busy.empty() && impl_->busy.back() == v->ring) impl_->busy.pop_back();
        throw;
    }
    // A full ring counts one drop in the segment, as the Metal route does.
    p->slot = caliper_live_segment_acquire(v->segment, nullptr);
    if (p->slot < 0) {
        ring.pending.pop_back();
        if (!ring.listed) impl_->busy.pop_back();
        return ticket;
    }
    ring.listed = true;
    p->ring = v->ring;
    p->meta = metadata(plan.meta, stamp_ns);
    p->generation = impl_->generation;
    p->epoch = epoch;
    auto* base = static_cast<uint8_t*>(i.host_ptr);
    p->dst = plan.slot;
    p->dst.mapping = ring.segment;
    p->dst.payload = reinterpret_cast<float*>(base + i.slot_offset[p->slot]);
    p->dst.values = static_cast<int64_t>(i.payload_bytes / sizeof(float));
    if (i.aux_bytes) p->dst.aux = reinterpret_cast<float*>(base + i.aux_offset[p->slot]);
    p->dst.labels = static_cast<int64_t>(i.aux_bytes / sizeof(float));
    p->dst.stats = reinterpret_cast<float*>(base + i.stats_offset[p->slot]);
    p->dst.ranges = p->meta.stats_count;
    ring.pending.back() = p;
    impl_->wake.notify_one();
    ticket.client_ = this;
    ticket.reservation_ = std::move(p);
    return ticket;
}

void LocalShmClient::set_view_epoch(const std::string& name, uint64_t epoch) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    auto it = impl_->views.find(name);
    if (it != impl_->views.end() && it->second.ring) it->second.ring->epoch = epoch;
}

StreamTicket::StreamTicket(StreamTicket&& other) noexcept
    : client_(other.client_), reservation_(std::move(other.reservation_)) {}

StreamTicket& StreamTicket::operator=(StreamTicket&& other) noexcept {
    std::swap(client_, other.client_);
    std::swap(reservation_, other.reservation_);
    return *this;
}

// No device work started, so the slot returns at once.
StreamTicket::~StreamTicket() {
    if (!reservation_) return;
    auto& impl = *client_->impl_;
    std::lock_guard<std::mutex> lock(impl.mu);
    auto ring = reservation_->ring.lock();
    auto& list = ring->pending;
    list.erase(std::find(list.begin(), list.end(), reservation_));
    caliper_live_segment_abandon(ring->segment.get(), reservation_->slot);
    // The worker removes an empty ring from its list at the next poll.
}

void StreamTicket::write(std::unique_ptr<StreamWrite> work, TensorView& cached, TensorView* aux) {
    auto p = std::move(reservation_);
    auto& impl = *client_->impl_;
    // The worker does not query or destroy the work before enqueue() ends.
    p->work = std::move(work);
    try {
        p->work->enqueue(p->dst, cached, aux);
    } catch (...) {
        // A kernel can already be in the queue. The worker gives the slot back
        // when a query proves that the device completed the work.
        std::lock_guard<std::mutex> lock(impl.mu);
        p->failed = true;
        p->written = true;
        throw;
    }
    std::lock_guard<std::mutex> lock(impl.mu);
    p->written = true;
}

LocalShmClient::LocalShmClient() : impl_(std::make_unique<Impl>()) {}
LocalShmClient::~LocalShmClient() { close(); }

void LocalShmClient::open(const LocalOptions& opts) {
    std::lock_guard<std::mutex> lk(impl_->mu);
    impl_->clear();
    if (!opts.session.empty() &&
        (opts.session.find('\0') != std::string::npos || !caliper_live::valid_session(opts.session.c_str())))
        throw std::invalid_argument("a session token has 1 to 20 characters of A-Z, a-z, 0-9, '.', '_' and '-'");
    CaliperLiveClientDesc d{};
    d.struct_size = sizeof d;
    d.session = opts.session.c_str();
    d.script = opts.script.empty() ? nullptr : opts.script.c_str();
    d.data_dir = opts.data_dir.empty() ? nullptr : opts.data_dir.c_str();
    if (!opts.write_session_file) d.flags = CALIPER_LIVE_CLIENT_NO_SESSION_FILE;
    impl_->client = caliper_live_client_open(&d);
    if (!impl_->client) throw std::runtime_error(caliper_live_last_error());
    impl_->data_dir = caliper_live::data_root(d.data_dir);
}

void LocalShmClient::close() {
    std::lock_guard<std::mutex> lk(impl_->mu);
    impl_->clear();
}

bool LocalShmClient::is_open() const {
    std::lock_guard<std::mutex> lk(impl_->mu);
    return impl_->client != nullptr;
}

std::string LocalShmClient::session() const {
    std::lock_guard<std::mutex> lk(impl_->mu);
    return caliper_live_client_session(impl_->client);
}

std::string LocalShmClient::session_file() const {
    std::lock_guard<std::mutex> lk(impl_->mu);
    return caliper_live_client_session_file(impl_->client);
}

std::string LocalShmClient::data_dir() const {
    std::lock_guard<std::mutex> lk(impl_->mu);
    return impl_->client ? impl_->data_dir : std::string();
}

bool LocalShmClient::attached() const {
    std::lock_guard<std::mutex> lk(impl_->mu);
    return caliper_live_client_attached(impl_->client) != 0;
}

void LocalShmClient::remove_view(const std::string& name) {
    std::lock_guard<std::mutex> lk(impl_->mu);
    auto it = impl_->views.find(name);
    if (it == impl_->views.end()) return;
    impl_->retire(it->second);
    caliper_live_client_remove_view(impl_->client, it->second.segment);
    impl_->views.erase(it);
}

bool LocalShmClient::publish_snapshot(const std::string& name, const PreparedSnapshot& snap,
                                      uint64_t stamp_ns) {
    std::lock_guard<std::mutex> lk(impl_->mu);
    auto* v = impl_->view(name, snap);
    if (!v) return false;
    const auto& i = v->info;
    const bool pad = i.kind == CALIPER_LIVE_KIND_POINTS && snap.shape[1] == 2;
    if (snap.data.size() != (pad ? i.payload_bytes / 3 * 2 : i.payload_bytes) ||
        snap.aux.size() != i.aux_bytes || snap.stats.size() > i.stats_bytes / sizeof(float)) return false;
    const int slot = caliper_live_segment_acquire(v->segment, nullptr);
    if (slot < 0) return false;

    auto* base = static_cast<uint8_t*>(i.host_ptr);
    auto* dst = base + i.slot_offset[slot];
    if (pad) {
        std::memset(dst, 0, i.payload_bytes);
        for (int64_t row = 0; row < snap.shape[0]; ++row)
            std::memcpy(dst + row * 3 * sizeof(float), snap.data.data() + row * 2 * sizeof(float),
                        2 * sizeof(float));
    } else {
        std::memcpy(dst, snap.data.data(), i.payload_bytes);
    }
    if (i.aux_bytes) std::memcpy(base + i.aux_offset[slot], snap.aux.data(), i.aux_bytes);
    auto* stats = reinterpret_cast<float*>(base + i.stats_offset[slot]);
    std::memset(stats, 0, i.stats_bytes);
    std::copy(snap.stats.begin(), snap.stats.end(), stats);
    const auto m = metadata(snap, stamp_ns);
    if (caliper_live_segment_publish(v->segment, slot, &m)) return true;
    caliper_live_segment_abandon(v->segment, slot);
    return false;
}

bool LocalShmClient::publish_audio_snapshot(const std::string& name, const PreparedSnapshot& snap,
                                            uint64_t stamp_ns, uint32_t sample_rate) {
    if (snap.kind != CALIPER_LIVE_KIND_AUDIO ||
        sample_rate < CALIPER_NET_AUDIO_MIN_RATE_HZ || sample_rate > CALIPER_NET_AUDIO_MAX_RATE_HZ) {
        return false;
    }
    std::lock_guard<std::mutex> lk(impl_->mu);
    auto* v = impl_->view(name, snap);
    if (!v) return false;
    const auto& i = v->info;
    if (snap.data.size() != i.payload_bytes || snap.stats.size() > i.stats_bytes / sizeof(float))
        return false;
    const int slot = caliper_live_segment_acquire(v->segment, nullptr);
    if (slot < 0) return false;

    auto* base = static_cast<uint8_t*>(i.host_ptr);
    if (i.payload_bytes) std::memcpy(base + i.slot_offset[slot], snap.data.data(), i.payload_bytes);
    auto* stats = reinterpret_cast<float*>(base + i.stats_offset[slot]);
    std::memset(stats, 0, i.stats_bytes);
    for (size_t k = 0; k < snap.stats.size(); ++k) stats[k] = static_cast<float>(snap.stats[k]);
    if (!caliper_live_segment_set_audio_rate(v->segment, slot, sample_rate)) {
        caliper_live_segment_abandon(v->segment, slot);
        return false;
    }
    const auto m = metadata(snap, stamp_ns);
    if (caliper_live_segment_publish(v->segment, slot, &m)) return true;
    caliper_live_segment_abandon(v->segment, slot);
    return false;
}

bool LocalShmClient::append_series(const std::string& name, const float* values, size_t count,
                                   uint64_t stamp_ns, bool publish, std::optional<int64_t> step) {
    if (!values || !count) return false;
    std::lock_guard<std::mutex> lk(impl_->mu);
    PreparedSnapshot desc;
    desc.kind = CALIPER_LIVE_KIND_SERIES;
    desc.shape = {static_cast<int64_t>(kSeriesLocalCapacity)};
    auto* v = impl_->view(name, desc, -1, step.has_value());
    if (!v) return false;
    if (step) {
        // Rate-limited calls form one ordered suffix. Keep the earliest cut even on eviction.
        auto& steps = v->steps;
        auto& samples = v->samples;
        v->cut = std::min(v->cut, *step);
        const size_t keep = std::lower_bound(steps.begin(), steps.end(), *step) - steps.begin();
        steps.resize(keep);
        samples.resize(keep);
        if (keep == kSeriesLocalCapacity) {
            steps.erase(steps.begin());
            samples.erase(samples.begin());
        }
        steps.push_back(*step);
        samples.push_back(*values);
        if (!publish) return false;
        CaliperLiveSeriesPublish update{};
        update.base = metadata(desc, stamp_ns);
        update.base.struct_size = sizeof update;
        update.axis = {steps.data(), v->cut};
        update.values = samples.data();
        update.count = steps.size();
        if (!caliper_live_segment_publish(v->segment, 0, &update.base)) return false;
        steps.clear();
        samples.clear();
        v->cut = INT64_MAX;
        return true;
    }
    auto* ring = reinterpret_cast<float*>(static_cast<uint8_t*>(v->info.host_ptr) + v->info.slot_offset[0]);
    const size_t n = std::min(count, kSeriesLocalCapacity);
    v->total += count;
    const size_t start = (v->total - n) % kSeriesLocalCapacity;
    const size_t first = std::min(n, kSeriesLocalCapacity - start);
    std::copy_n(values + (count - n), first, ring + start);
    std::copy_n(values + (count - n) + first, n - first, ring);
    if (!publish) return false;
    auto m = metadata(desc, stamp_ns);
    m.series_total = v->total;
    return caliper_live_segment_publish(v->segment, 0, &m) != 0;
}

}  // namespace caliper::detail
