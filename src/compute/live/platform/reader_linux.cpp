#include "compute/live/shared_source.h"
#include "compute/live/platform/ownership_linux.h"
#include "compute/live/live_cuda.h"
#include "protocol/base/cuda_driver.h"
#include <dlfcn.h>

namespace caliper_live {
// An open descriptor remains tied to the original object even if the name
// is removed or replaced. Writers do not resize an initialized segment.
bool shm_size_ok(const struct stat& st, uint64_t len) {
    if (!mapping_length_ok(len) || st.st_size < (off_t)len) return false;
    // A sized but unreserved tmpfs object is not a live writable segment.
    if (st.st_size != (off_t)len || st.st_blocks < 0 ||
        (uint64_t)st.st_blocks < len / 512) return false;
    return true;
}

// A block count can hide a hole. Reserve the actual extent before use.
int reserve_backing(int fd, uint64_t len) { return posix_fallocate(fd, 0, static_cast<off_t>(len)); }

namespace {
// The admission of one Linux reader: the reader lock and the control mapping.
// The source shares it with the claim of each pending CUDA read. The lock thus
// closes only after the source and the last such claim have gone, and each
// claim clears its word before it drops its reference. A second reader clears
// all claims when it first maps a view, so it must not be admitted while a
// kernel still reads a claimed slot. A fork child has the object but not the
// lock (LockFd), and then neither the child nor its claims write a reader word.
struct Admission {
    explicit Admission(std::shared_ptr<void> mapping) : control(std::move(mapping)) {}
    ~Admission() {
        // The PID reports the holder of the lock, so it goes just before the lock.
        auto* ctl = static_cast<CaliperLiveControl*>(control.get());
        if (held() && load_acquire(&ctl->viewer_pid) == (int32_t)getpid())
            store_release(&ctl->viewer_pid, (int32_t)0);
    }
    bool held() const { return lock.get() >= 0; }

    std::shared_ptr<void> control;
    LockFd lock;
};

// The claim of one pending CUDA read, on the view mapping that it reads. The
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

// The POSIX objects also ship in the SDK-free Python wheel.
struct Events {
    void* driver = dlopen("libcuda.so.1", RTLD_LAZY | RTLD_LOCAL);
    template<class T> T symbol(const char* name) {
        return driver ? reinterpret_cast<T>(dlsym(driver, name)) : nullptr;
    }
    using Unary = int (*)(void*);
    int (*current)(void**) = symbol<decltype(current)>("cuCtxGetCurrent");
    int (*device)(int*) = symbol<decltype(device)>("cuCtxGetDevice");
    int (*context)(void*, void**) = symbol<decltype(context)>("cuStreamGetCtx");
    int (*capturing)(void*, int*) = symbol<decltype(capturing)>("cuStreamIsCapturing");
    int (*create)(void**, unsigned) = symbol<decltype(create)>("cuEventCreate");
    int (*record)(void*, void*) = symbol<decltype(record)>("cuEventRecord");
    Unary query = symbol<Unary>("cuEventQuery");
    Unary wait = symbol<Unary>("cuEventSynchronize");
    Unary destroy = symbol<Unary>("cuEventDestroy_v2");
    Unary drain = symbol<Unary>("cuStreamSynchronize");

    bool supports(void* stream, void** ctx, int* ordinal) const {
        void* active = nullptr;
        int capture = 0;
        return stream && current && device && context && capturing && create && record &&
               query && wait && destroy && drain && !current(&active) && active &&
               !context(stream, ctx) && *ctx == active && !capturing(stream, &capture) && !capture &&
               !device(ordinal) && caliper_host::cudadrv::query_device(*ordinal).ats_access;
    }
};

struct PendingRead final : CudaRead {
    explicit PendingRead(const Events& api) : cu(api) {}
    const Events& cu;
    void* context = nullptr;
    void* stream = nullptr;
    void* event = nullptr;
    std::unique_ptr<Claim> claim;
    bool recorded = false;
    ReadStatus status = ReadStatus::Pending;

    bool current() const {
        void* active = nullptr;
        return claim->admission->held() && !cu.current(&active) && active == context;
    }

    ReadStatus poll() override {
        if (status != ReadStatus::Pending) return status;
        if (!current()) return ReadStatus::Failed;
        constexpr int not_ready = 600;  // CUDA_ERROR_NOT_READY in cuda.h
        const int result = cu.query(event);
        if (result != not_ready) status = result ? ReadStatus::Failed : ReadStatus::Complete;
        return status;
    }

    bool wait() override {
        if (status == ReadStatus::Pending && recorded && current())
            status = cu.wait(event) ? ReadStatus::Failed : ReadStatus::Complete;
        return status == ReadStatus::Complete;
    }

    ~PendingRead() override {
        if (!event) return;
        // A failed submission can already have queued reads. An event error
        // gives no completion proof either. Keep the claim, and with it the
        // mappings and the reader lock, if the drain fails.
        if (!wait() && (!current() || cu.drain(stream))) {
            claim.release();
            return;
        }
        cu.destroy(event);
    }
};

class LinuxSource final : public ShmSource {
public:
    using ShmSource::ShmSource;
    ~LinuxSource() override {
        // The last pending read releases the lock and clears the PID.
        detach(false);
    }

    bool prepare(const std::string& name, const struct stat& identity) override {
        // A lock needs its own description because the mapping can outlive it.
        reader_.open([&] { return shm_open(name.c_str(), O_RDWR, 0); });
        struct stat locked{};
        return reader_.get() >= 0 && fstat(reader_.get(), &locked) == 0 && same_file(identity, locked);
    }

    std::string claim(const CaliperLiveControl&) override {
        if (!ofd_try_lock(reader_.get(), kReaderLockByte))
            return "session has a reader (one viewer per session)";
        return {};
    }

    void begin() override {
        admission_ = std::make_shared<Admission>(control_);
        admission_->lock.take(reader_);
        // A reader that died can leave a heartbeat and PID in the control.
        store_release(&ctl_->viewer_heartbeat_ns, (uint64_t)0);
        store_release(&ctl_->viewer_pid, (int32_t)0);
    }
    // The session file must name the producer of this control. The test
    // compares stored values, as the session list does, and makes no process
    // lookup. Call it before the first sync, while the source has no claim.
    bool enable_cuda(const SessionFile& file) {
        cuda_ = file.session == session_ && file.pid == pid_ &&
                file.protocol == (int32_t)CALIPER_LIVE_PROTOCOL_VERSION && file.start_unix_ms &&
                file.start_unix_ms == start_ms_ && !file.boot.empty() && file.boot == boot_id() &&
                producer_alive();
        if (cuda_ && file.control_ino) {
            struct stat dir{}, ctl{};
            cuda_ = stat("/dev/shm", &dir) == 0 && file.shm_dev == (uint64_t)dir.st_dev &&
                    file.shm_dir_ino == (uint64_t)dir.st_ino &&
                    fstat(admission_->lock.get(), &ctl) == 0 && file.control_ino == (uint64_t)ctl.st_ino &&
                    ctl.st_dev == dir.st_dev;
        }
        owns_claims_ = !cuda_;
        return cuda_;
    }

    std::unique_ptr<Claim> claim_cuda(uint64_t key, uint64_t after_seq, CudaSlot* out, std::string* error) {
        auto fail = [&](const char* reason) -> std::unique_ptr<Claim> {
            if (error) *error = reason;
            return {};
        };
        Mapped* m = find(key);
        if (!cuda_ || !m || m->layout.slot_count == 1) return fail("This view cannot supply a CUDA slot.");
        if (!admitted()) return fail("The CUDA source lost its reader lock.");
        auto* h = m->hdr;
        const uint32_t s = load_seqcst(&h->published_slot);
        const uint32_t old = load_seqcst(&h->viewer_reading_slot);
        const uint32_t prev = load_seqcst(&h->viewer_prev_slot);
        if (s == CALIPER_LIVE_SLOT_NONE) return {};
        if (s >= m->layout.slot_count) return fail("Invalid published CUDA slot.");
        // A held slot has stable metadata. A poll of the current frame needs
        // no new claim, even while its predecessor is still on display.
        const bool held = s == old || s == prev;
        if (held && h->slot[s].seq <= after_seq) return {};
        if (old != CALIPER_LIVE_SLOT_NONE && prev != CALIPER_LIVE_SLOT_NONE)
            return fail(caliper_live::kCudaClaimsBusy);
        if (held) return fail("The published CUDA slot already has a reader claim.");

        std::unique_ptr<Claim> claim(new Claim{admission_, m->mapping, s});
        // Writers load reading before previous. Never reverse this transfer,
        // even when a concurrent publish invalidates the provisional claim.
        if (old != CALIPER_LIVE_SLOT_NONE) store_seqcst(&h->viewer_prev_slot, old);
        store_seqcst(&h->viewer_reading_slot, s);
        if (load_seqcst(&h->published_slot) != s) return {};  // Lost the publication race. Retry next poll.
        const CaliperLiveSlotMeta meta = h->slot[s];
        if (m->kind == CALIPER_LIVE_KIND_POINTS &&
            ((meta.points_dims != 2 && meta.points_dims != 3) || meta.label_count < 0 ||
             (meta.label_count && !m->aux_count))) return fail("Invalid CUDA point metadata.");
        if (meta.stats_count < 0 || (uint64_t)meta.stats_count > m->layout.stats_bytes / sizeof(float))
            return fail("Invalid CUDA slot statistics.");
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

private:
    bool producer_present() const override { return admitted() && producer_lock_held(admission_->lock.get()); }
    bool admitted() const override { return admission_ && admission_->held(); }
    bool attach_buffer(const std::shared_ptr<void>&, size_t, std::shared_ptr<void>&) override {
        return true;  // The Linux reader uses the shared mapping directly.
    }

    // True while the control name is still the control of this source. A
    // producer links views only while its control has the name, and an
    // unlinked control does not get the name back. A view that the source
    // opened before a true result thus belongs to this control's producer.
    bool control_has_name() const override {
        struct stat mine{}, named{};
        return admitted() && fstat(admission_->lock.get(), &mine) == 0 &&
               lstat(("/dev/shm" + ctl_name(session_)).c_str(), &named) == 0 && same_file(mine, named);
    }
    LockFd reader_;
    std::shared_ptr<Admission> admission_;   // the reader lock, shared with pending CUDA reads
    bool                cuda_ = false;
};

}  // namespace

std::unique_ptr<ShmSource> make_reader(const std::string& session, void*, std::string*) {
    return std::make_unique<LinuxSource>(session);
}

std::unique_ptr<Source> open_cuda_source(const std::string& session, const std::string& file,
                                         std::string* error, OpenFail* why) {
    if (why) *why = OpenFail::Refused;
    SessionFile owner;
    if (!read_session_file(file, &owner)) {
        *error = "CUDA reads require the live session file";
        return {};
    }
    auto source = open_shm_source(session, nullptr, error, why);
    if (!source) return {};
    if (!static_cast<LinuxSource&>(*source).enable_cuda(owner)) {
        if (why) *why = OpenFail::Refused;
        *error = "session file does not identify the live producer";
        return {};
    }
    return source;
}

std::unique_ptr<CudaRead> read_cuda(Source& source, uint64_t key, uint64_t after_seq,
                                    void* stream, const CudaSubmit& submit, std::string* error) {
    if (error) error->clear();
    auto fail = [&](const char* reason) -> std::unique_ptr<CudaRead> {
        if (error) *error = reason;
        return {};
    };
    if (!stream || !submit) return fail("A CUDA read needs a stream and a callback.");
    auto* shm = dynamic_cast<LinuxSource*>(&source);
    static const Events cu;
    auto read = std::make_unique<PendingRead>(cu);
    CudaSlot slot;
    if (!shm) return fail("A CUDA read needs a shared memory source.");
    if (!cu.supports(stream, &read->context, &slot.device))
        return fail("The CUDA stream, context or device cannot read shared slots.");
    slot.context = read->context;
    read->claim = shm->claim_cuda(key, after_seq, &slot, error);
    if (!read->claim) return {};
    if (cu.create(&read->event, 0)) return fail("CUDA could not create a completion event.");
    read->stream = stream;
    if (!submit(slot, stream)) return fail("The CUDA read callback failed.");
    if (!read->current() || cu.record(read->event, stream))
        return fail("CUDA could not record completion for the claimed live slot.");
    read->recorded = true;
    return read;
}
}  // namespace caliper_live
