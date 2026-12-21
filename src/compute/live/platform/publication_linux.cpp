#include "compute/live/platform/publication.h"
#include "compute/live/platform/ownership_linux.h"

namespace caliper_live {

struct Publication::State {
    LockFd control;
    LockFd record;
    struct stat pid_namespace{};
    pid_t pid = 0;
};

Publication::Publication() : state(std::make_unique<State>()) {}
Publication::~Publication() = default;

bool Publication::owner(const CaliperLiveControl&) const {
    struct stat current{};
    return state->control.get() >= 0 && state->pid == getpid() &&
           stat("/proc/self/ns/pid", &current) == 0 && same_file(state->pid_namespace, current);
}

bool token_suffix(uint32_t& suffix) {
    if (getentropy(&suffix, sizeof suffix) != 0) return false;
    suffix &= 0xffffffu;  // The session suffix has six hex digits.
    return true;
}

const char* program_name() {
    return program_invocation_short_name ? program_invocation_short_name : "caliper";
}

int allocate_shm(const std::string&, uint64_t len, int& fd) {
    // Reserve the full extent before publication. A sparse mapping can fault at capacity.
    fd = open("/dev/shm", O_TMPFILE | O_RDWR | O_CLOEXEC, 0600);
    return fd < 0 ? errno : posix_fallocate(fd, 0, static_cast<off_t>(len));
}

void discard_shm(const std::string&) {}  // Closing the unnamed file discards it.

static std::string proc_path(int fd) { return "/proc/self/fd/" + std::to_string(fd); }

static int publish(int fd, const std::string& name) {
    return linkat(AT_FDCWD, proc_path(fd).c_str(), AT_FDCWD, ("/dev/shm" + name).c_str(),
                  AT_SYMLINK_FOLLOW) == 0 ? 0 : errno;
}

std::string Publication::create_control(NewShm& shm, const std::string& session, const std::string& name,
                                        uint64_t len, std::shared_ptr<void>& mapping) {
    state->pid = getpid();
    if (stat("/proc/self/ns/pid", &state->pid_namespace) != 0)
        return std::string("PID namespace: ") + std::strerror(errno);
    if (!reclaim_shm_session(session)) return "session '" + session + "' is in use";
    int error = 0;
    mapping = shm.create(name, len, &error);
    if (!mapping) return "cannot allocate shm '" + name + "': " + std::strerror(error);
    return {};
}

std::string Publication::publish_control(NewShm& shm, const std::string& session, const std::string& name, void*) {
    // Hold the lock on a separate description before any other process sees the name.
    state->control.open([&] { return open(proc_path(shm.fd).c_str(), O_WRONLY | O_CLOEXEC); });
    if (state->control.get() < 0 || flock(state->control.get(), LOCK_EX | LOCK_NB) != 0)
        return std::string("producer lock: ") + std::strerror(errno);
    int error = publish(shm.fd, name);
    if (error == EEXIST && reclaim_shm_session(session)) error = publish(shm.fd, name);
    if (error == EEXIST) return "session '" + session + "' is in use";
    if (error) return "cannot publish shm '" + name + "': " + std::strerror(error);
    return {};
}

bool Publication::write_record(const std::string& dir, std::string& file, SessionFile& meta, std::string* why) {
    meta.boot = boot_id();
    struct stat shm{}, ctl{};
    if (stat("/dev/shm", &shm) != 0 || fstat(state->control.get(), &ctl) != 0 || shm.st_dev != ctl.st_dev) {
        *why = "cannot identify shared memory";
        return false;
    }
    meta.shm_dev = shm.st_dev;
    meta.shm_dir_ino = shm.st_ino;
    meta.control_ino = ctl.st_ino;
    const std::string stem = dir + "/session-" + std::to_string(meta.pid) + "-" + meta.session;
    return write_owned_session_file(file, stem, meta, why, state->record);
}

void Publication::update_record(std::string& file, const SessionFile& meta) {
    write_owned_session_file(file, {}, meta, nullptr, state->record);
}

void Publication::remove_record(const std::string& file, const SessionFile& meta, bool complete) {
    if (complete) remove_session_file(file, meta, state->record.get());
}

bool Publication::unlink_control(const std::string& name) {
    struct stat identity{};
    return fstat(state->control.get(), &identity) == 0 && unlink_owned_shm(name, identity);
}

bool Publication::attach_buffer(const std::shared_ptr<void>&, uint64_t, std::shared_ptr<void>&) {
    return true;  // The Linux producer writes directly into the shared mapping.
}

std::string create_view(NewShm& shm, ViewName& name, uint64_t len, std::shared_ptr<void>& mapping, struct stat& identity) {
    if (name.next_id > kMaxViewId) return "view id space exhausted for this session";
    int error = 0;
    mapping = shm.create({}, len, &error);
    if (!mapping) return std::string("cannot allocate shm: ") + std::strerror(error);
    if (fstat(shm.fd, &identity) != 0) return std::string("fstat(view): ") + std::strerror(errno);
    return {};
}

std::string publish_view(NewShm& shm, ViewName& name, CaliperLiveSegmentHeader& header, CaliperLiveViewEntry& row) {
    // Choose a name only when the initialized segment can become visible.
    int error;
    do {
        if (!name.next()) return "view id space exhausted for this session";
        name.assign(header, row);
        error = publish(shm.fd, name.name);
    } while (error == EEXIST);
    if (error) return "cannot publish shm '" + name.name + "': " + std::strerror(error);
    return {};
}

bool unlink_view_mapping(const std::string& name, const struct stat& identity) {
    return unlink_owned_shm(name, identity);
}

}  // namespace caliper_live
