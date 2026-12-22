// live_run.cpp: the viewer-side shared-memory transport (a caliper_live::
// Source) and session discovery (caliper_live_list_sessions).
//
// The viewer maps each view once. The adapter retains the published pages
// through the final draw. Only the reader thread changes a claim. A stale
// name or invalid layout cannot supply a snapshot.
//
// Discovery reads <root>/live/*.json. Linux checks locks on a matching
// control or the record itself. macOS uses the PID and process start time.
// Cleanup checks the identity of each object before it removes a name.
#include "compute/live/shared_source.h"

namespace caliper_live {

// Consume this open file description. A reader lock uses a separate one
// because a fork child can keep the mapping alive.
static std::shared_ptr<void> map_session_file(int fd, uint64_t len, std::string& reason) {
    caliper::device::SegmentFile file{fd};
    auto* host = caliper::device::find(CALIPER_DEV_CPU);
    auto segment = host->open_segment({{}, len, 0, &file}, reason);
    close(fd);
    return segment ? std::move(segment->memory.owner) : std::shared_ptr<void>{};
}

std::unique_ptr<ShmSource> open_mapping(const std::string& session, void* native_device,
                                        std::string* err, OpenFail* fail,
                                        caliper::device::DeviceAdapter* adapter) {
    OpenFail dummy;
    OpenFail& f = fail ? *fail : dummy;
    f = OpenFail::Refused;
    if (!valid_session(session.c_str())) {
        *err = "session must be 1..20 chars of [A-Za-z0-9._-]";
        return nullptr;
    }
    if (!adapter) adapter = caliper::device::local_storage(*err);
    if (!adapter) return {};
    // A graphics import requires the viewer's own device, even on a multi-device host.
    if (caliper::device::description(adapter->kind())->supports(caliper::device::Export::NativeBuffer) && !native_device) {
        *err = "no renderer device";
        return nullptr;
    }
    auto device = adapter->native_device(native_device, nullptr).handle;
    auto source = make_reader(session, *adapter, std::move(device));
    const std::string name = ctl_name(session);
    int fd = shm_open(name.c_str(), O_RDWR, 0);
    if (fd < 0) {
        if (errno == ENOENT) f = OpenFail::Missing;
        *err = "no live session '" + session + "' (shm_open('" + name + "'): " +
               std::strerror(errno) + ")";
        return nullptr;
    }
    struct stat st{};
    const uint64_t len = ctl_bytes();
    const bool stat_ok = fstat(fd, &st) == 0;
    if (!stat_ok || !shm_size_ok(st, len)) {
        close(fd);
        if (stat_ok && st.st_size == 0) f = OpenFail::Starting;
        *err = "session '" + session + "': control segment size or backing is invalid";
        return nullptr;
    }
    std::string reason;
    auto control = map_session_file(fd, len, reason);
    if (!control) {
        *err = "control backing: " + reason;
        return nullptr;
    }
    if (!source->prepare(name, st)) {
        *err = "session '" + session + "': control changed during open";
        return nullptr;
    }
    auto* ctl = static_cast<CaliperLiveControl*>(control.get());
    std::string why;
    const uint64_t magic = load_acquire(&ctl->magic);
    if (magic == 0) {
        f = OpenFail::Starting;
        why = "session is still starting";
    } else if (magic != CALIPER_LIVE_CTL_MAGIC) {
        why = "bad control magic";
    } else if (ctl->version != CALIPER_LIVE_PROTOCOL_VERSION) {
        why = "protocol version mismatch (session v" + std::to_string(ctl->version) + ", viewer v" +
              std::to_string(CALIPER_LIVE_PROTOCOL_VERSION) + ")";
    } else if (ctl->struct_size < sizeof(CaliperLiveControl) ||
               ctl->entry_size != sizeof(CaliperLiveViewEntry) ||
               ctl->max_views != CALIPER_LIVE_MAX_VIEWS || ctl->client_pid <= 0 ||
               cstr(ctl->session, sizeof ctl->session) != session) {
        why = "control layout mismatch";
    } else {
        // One viewer per session: the claims are single-reader words.
        why = source->claim(*ctl);
    }
    if (!why.empty()) {
        *err = "session '" + session + "': " + why;
        return nullptr;
    }
    f = OpenFail::None;
    source->attach(std::move(control));
    return source;
}

std::unique_ptr<Source> open_shm_source(const std::string& session, void* device,
                                        std::string* error, OpenFail* why) {
    return open_mapping(session, device, error, why, nullptr);
}

}  // namespace caliper_live
