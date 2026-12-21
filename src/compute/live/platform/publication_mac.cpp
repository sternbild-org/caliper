#include "compute/live/platform/publication.h"
#include "compute/live/platform/live_metal_mac.h"

#include <set>

namespace caliper_live {

bool reclaim_orphan_view(const std::string& session, const std::string& name);

struct Publication::State {
    int record = -1;
    std::shared_ptr<void> device;
    ~State() { if (record >= 0) close(record); }
};

Publication::Publication() : state(std::make_unique<State>()) {}
Publication::~Publication() = default;

bool Publication::owner(const CaliperLiveControl& ctl) const { return ctl.client_pid == getpid(); }

bool token_suffix(uint32_t& suffix) {
    suffix = arc4random_uniform(0x1000000u);  // The session suffix has six hex digits.
    return true;
}

const char* program_name() {
    const char* name = getprogname();
    return name ? name : "caliper";
}

int allocate_shm(const std::string& name, uint64_t len, int& fd) {
    // Exclusive creation protects an existing session. Only the owner can open this mapping.
    fd = shm_open(name.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd < 0) return errno;
    return ftruncate(fd, static_cast<off_t>(len)) == 0 ? 0 : errno;
}

void discard_shm(const std::string& name) { shm_unlink(name.c_str()); }

std::string Publication::create_control(NewShm& shm, const std::string& session, const std::string& name,
                                        uint64_t len, std::shared_ptr<void>& mapping) {
    int error = 0;
    mapping = shm.create(name, len, &error);
    if (!mapping && error == EEXIST && reclaim_shm_session(session))
        mapping = shm.create(name, len, &error);
    if (!mapping && error == EEXIST) return "session '" + session + "' is in use";
    if (!mapping) return "cannot allocate shm '" + name + "': " + std::strerror(error);
    return {};
}

std::string Publication::publish_control(NewShm&, const std::string&, const std::string&, void* device) {
    // The name already exists. The control magic signals that the mapping is ready.
    state->device = retain_metal_device(device);
    return {};
}

static std::mutex& files_mu() { static std::mutex m; return m; }
static std::set<std::string>& files_open() { static std::set<std::string> s; return s; }

bool Publication::write_record(const std::string& dir, std::string& file, SessionFile& meta, std::string* why) {
    // A second client in this process needs a separate record.
    const std::string stem = dir + "/" + std::to_string(meta.pid);
    {
        std::lock_guard<std::mutex> lock(files_mu());
        file = stem + ".json";
        if (files_open().count(file)) file = stem + "-" + meta.session + ".json";
        files_open().insert(file);
    }
    return write_session_file(file, meta, why, &state->record);
}

void Publication::update_record(std::string& file, const SessionFile& meta) {
    write_session_file(file, meta, nullptr, &state->record);
}

void Publication::remove_record(const std::string& file, const SessionFile& meta, bool complete) {
    if (complete && state->record >= 0) remove_session_file(file, meta, state->record);
    std::lock_guard<std::mutex> lock(files_mu());
    files_open().erase(file);
}

bool Publication::unlink_control(const std::string& name) {
    return shm_unlink(name.c_str()) == 0 || errno == ENOENT;
}

bool Publication::attach_buffer(const std::shared_ptr<void>& mapping, uint64_t size, std::shared_ptr<void>& buffer) {
    if (!state->device) return true;  // A host-only client needs no device buffer.
    buffer = wrap_metal_mapping(state->device.get(), mapping, static_cast<size_t>(size));
    return static_cast<bool>(buffer);
}

std::string create_view(NewShm& shm, ViewName& name, uint64_t len, std::shared_ptr<void>& mapping, struct stat&) {
    int error = 0;
    do {
        if (!name.next()) return "view id space exhausted for this session";
        mapping = shm.create(name.name, len, &error);
        if (!mapping && error == EEXIST && reclaim_orphan_view(name.session, name.name))
            mapping = shm.create(name.name, len, &error);
    } while (!mapping && error == EEXIST);
    if (!mapping) return std::string("cannot allocate shm: ") + std::strerror(error);
    return {};
}

std::string publish_view(NewShm&, ViewName& name, CaliperLiveSegmentHeader& header, CaliperLiveViewEntry& row) {
    name.assign(header, row);
    return {};
}

bool unlink_view_mapping(const std::string& name, const struct stat&) {
    return shm_unlink(name.c_str()) == 0 || errno == ENOENT;
}

}  // namespace caliper_live
