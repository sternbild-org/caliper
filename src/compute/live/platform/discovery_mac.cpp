#include "compute/live/platform/discovery.h"

namespace caliper_live {

bool version_2_runs(const std::string&, const SessionFile& record) {
    if (!pid_alive(record.pid)) return false;
    const uint64_t now = proc_start_us(record.pid);
    return !record.proc_start_us || !now || now == record.proc_start_us;
}

StreamHost::StreamHost(std::string hostname) : name(std::move(hostname)) {}

bool StreamHost::accepts(uint64_t version, const std::string&, uint64_t) const {
    return version == 1;  // The Mac writer uses the process identity format.
}

bool StreamHost::candidate(int directory, const std::string& n, bool&) const {
    const size_t tmp = n.find(".json.tmp.");
    if (tmp != std::string::npos) {
        const int32_t writer = (int32_t)std::atoi(n.c_str() + tmp + 10);
        struct stat st{};
        if (!pid_alive(writer) && fstatat(directory, n.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0 && st.st_uid == getuid())
            unlinkat(directory, n.c_str(), 0);
        return false;
    }
    return true;
}

struct StreamRecord::Handle {
    int fd = -1;
    ~Handle() { if (fd >= 0) close(fd); }
};

StreamRecord::StreamRecord(int directory, const std::string& name, int flags)
    : handle_(std::make_unique<Handle>()) {
    handle_->fd = openat(directory, name.c_str(), O_RDONLY | flags);
}

StreamRecord::~StreamRecord() = default;
int StreamRecord::get() const { return handle_->fd; }

bool StreamRecord::live(int directory, const std::string& name, const struct stat& st, bool,
                        int32_t pid, uint64_t start_ms) const {
    struct stat current{};
    // A process on this host must have started before it wrote the record.
    const uint64_t proc_us = proc_start_us((int32_t)pid);
    if (!pid_alive((int32_t)pid) || (proc_us && start_ms && proc_us > start_ms * 1000ull + 1000000ull)) {
        if (fstatat(directory, name.c_str(), &current, AT_SYMLINK_NOFOLLOW) == 0 && same_file(st, current))
            unlinkat(directory, name.c_str(), 0);
        return false;
    }
    return true;
}

}  // namespace caliper_live
