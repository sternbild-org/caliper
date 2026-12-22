#include "compute/live/shared_source.h"
#include "compute/live/platform/ownership_linux.h"
#include "compute/live/stream_slot.h"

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

namespace {
// The admission of one Linux reader: the reader lock and the control mapping.
// The source shares it with the claim of each pending stream read. The lock thus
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
    bool enable_stream(const SessionFile& file, caliper::device::DeviceAdapter& streams) {
        bool matches = file.session == session_ && file.pid == pid_ &&
                file.protocol == (int32_t)CALIPER_LIVE_PROTOCOL_VERSION && file.start_unix_ms &&
                file.start_unix_ms == start_ms_ && !file.boot.empty() && file.boot == boot_id() &&
                producer_alive();
        if (matches && file.control_ino) {
            struct stat dir{}, ctl{};
            matches = stat("/dev/shm", &dir) == 0 && file.shm_dev == (uint64_t)dir.st_dev &&
                    file.shm_dir_ino == (uint64_t)dir.st_ino &&
                    fstat(admission_->lock.get(), &ctl) == 0 && file.control_ino == (uint64_t)ctl.st_ino &&
                    ctl.st_dev == dir.st_dev;
        }
        if (!matches) return false;
        streams_ = &streams;
        owns_claims_ = false;
        return true;
    }

    std::unique_ptr<Read> read_slot(uint64_t key, uint64_t after, void* stream,
                                    const StreamSubmit& submit, std::string* error) override {
        std::string reason;
        auto& message = error ? *error : reason;
        message.clear();
        if (!streams_ || !stream || !submit) {
            message = "A shared read requires an ordered stream and a callback.";
            return {};
        }
        StreamSlot slot;
        auto claim = claim_slot(key, after, &slot, &message);
        if (!claim) return {};
        // Publication already proves the write. The completion event protects
        // both the slot and the reader lock, even after the source closes.
        caliper::device::Segment segment{};
        segment.memory = slot.snapshot.memory;
        segment.memory.owner = std::move(claim);
        segment.data = segment.host_pointer = segment.memory.handle;
        segment.bytes = slot.segment_bytes;
        return streams_->read(segment, {{}, stream, [&](const auto& input, void* queue) {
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
        if (!streams_ || !m || m->layout.slot_count == 1) return fail("This view cannot supply a stream slot.");
        if (!admitted()) return fail("The stream source lost its reader lock.");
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

private:
    bool producer_present() const override { return admitted() && producer_lock_held(admission_->lock.get()); }
    bool admitted() const override { return admission_ && admission_->held(); }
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
    std::shared_ptr<Admission> admission_;   // the reader lock, shared with pending stream reads
    caliper::device::DeviceAdapter* streams_ = nullptr;
};

}  // namespace

std::unique_ptr<ShmSource> make_reader(const std::string& session, caliper::device::DeviceAdapter& adapter,
                                       std::shared_ptr<void> device) {
    return std::make_unique<LinuxSource>(session, adapter, std::move(device));
}

std::unique_ptr<Source> open_stream_source(const std::string& session, const std::string& file,
                                         std::string* error, OpenFail* why) {
    if (why) *why = OpenFail::Refused;
    SessionFile owner;
    if (!read_session_file(file, &owner)) {
        *error = "Stream reads require the live session file";
        return {};
    }
    auto* streams = caliper::device::select(caliper::device::Export::Stream, *error);
    if (!streams) return {};
    // The control, view table and CPU series must be readable without a GPU.
    // The stream adapter checks the caller's device when a slot read starts.
    auto* host = caliper::device::find(CALIPER_DEV_CPU);
    auto source = open_mapping(session, nullptr, error, why, host);
    if (!source) return {};
    if (!static_cast<LinuxSource&>(*source).enable_stream(owner, *streams)) {
        if (why) *why = OpenFail::Refused;
        *error = "session file does not identify the live producer";
        return {};
    }
    return source;
}
}  // namespace caliper_live
