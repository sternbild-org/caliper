// live_run.cpp: the viewer-side shared-memory transport (a caliper_live::
// Source) and session discovery (caliper_live_list_sessions).
//
// THE SOURCE maps another process's live session (caliper/live.h) and hands
// ../../runtime/live/live_core.cpp completed snapshots as a mapping and byte offsets. The viewer
// never creates or unlinks a name. It maps the control segment and each view
// segment read-write (it writes only the words that belong to it: the two
// claims, viewer_seq, skipped_viewer, the heartbeat) and wraps each view
// segment once as an MTLBuffer on the RENDERER's device, so the embed core's
// import (which refuses a buffer from another device) takes it as is.
// On Apple the MTLBuffer retains the mapping in its deallocator, so a
// view removed while a GPU pass still reads it stays mapped until that command
// buffer retires.
//
// Discovery reads <root>/live/*.json. Linux checks locks on a matching
// control or the record itself. macOS uses the PID and process start time.
// Cleanup checks the identity of each object before it removes a name.
#include "compute/live/shared_source.h"

namespace caliper_live {

std::shared_ptr<void> map_view_segment(const char* name, uint64_t len) {
    const int fd = shm_open(name, O_RDWR, 0);
    if (fd < 0) return {};
    struct stat st{};
    bool backed = fstat(fd, &st) == 0 && shm_size_ok(st, len);
    if (backed) backed = reserve_backing(fd, len) == 0;
    void* base = backed ? mmap(nullptr, (size_t)len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)
                       : MAP_FAILED;
    close(fd);
    return base == MAP_FAILED ? std::shared_ptr<void>{} : own_mapping(base, (size_t)len);
}


std::unique_ptr<Source> open_shm_source(const std::string& session, void* mtl_device,
                                        std::string* err, OpenFail* fail) {
    OpenFail dummy;
    OpenFail& f = fail ? *fail : dummy;
    f = OpenFail::Refused;
    if (!valid_session(session.c_str())) {
        *err = "session must be 1..20 chars of [A-Za-z0-9._-]";
        return nullptr;
    }
    auto source = make_reader(session, mtl_device, err);
    if (!source) return nullptr;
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
    const int reserve_error = reserve_backing(fd, len);
    if (reserve_error) {
        close(fd);
        *err = std::string("control backing: ") + std::strerror(reserve_error);
        return nullptr;
    }
    void* p = mmap(nullptr, (size_t)len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    const int map_error = errno;
    close(fd);
    if (!source->prepare(name, st)) {
        if (p != MAP_FAILED) munmap(p, (size_t)len);
        *err = "session '" + session + "': control changed during open";
        return nullptr;
    }
    if (p == MAP_FAILED) {
        *err = std::string("mmap(control): ") + std::strerror(map_error);
        return nullptr;
    }
    auto control = own_mapping(p, (size_t)len);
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

}  // namespace caliper_live
