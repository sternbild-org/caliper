#pragma once

#include "compute/live/shared_source.h"

namespace caliper_live {
// Read-only look at a session's control segment.
struct CtlPeek {
    bool     inspected = false;
    bool     ok = false;
    uint64_t magic = 0;
    int32_t  client_pid = 0;
    int32_t  any_version_pid = 0;   // identity for any version with the same table shape
    uint32_t version = 0;
    uint64_t start_ms = 0;
    uint32_t state = 0;
    int32_t  views = 0;
    int32_t  viewer_pid = 0;
    uint64_t heartbeat_age_ns = UINT64_MAX;
    bool     missing = false;
    bool     reader = false;
    uint64_t inode = 0;
    LockState producer = LockState::Unknown;
    std::vector<std::string> segments;
};

CtlPeek peek_ctl(int fd, const struct stat& st, const std::string& session);
CtlPeek peek_ctl(const std::string& session);
void reclaim(const std::string& path, const SessionFile& f, const struct stat& identity);
bool reclaim_view(const std::string& session, const std::string& name, int32_t pid, const CtlPeek* ctl);
bool control_is_current(const std::string& session, const struct stat& identity, const CtlPeek& before);

extern const int kPeekFlags;
bool inspect_control(const struct stat& st, bool full);
void inspect_locks(int fd, const struct stat& st, CtlPeek& result);
bool same_control(int fd, const std::string& session, const struct stat& identity,
                  const struct stat& current, const CtlPeek& before);
bool stale_temp(int32_t writer, const char* suffix, const char* end);
bool allow_foreign_view(const CtlPeek* ctl);
bool view_owner(const CaliperLiveSegmentHeader* header, const CtlPeek* ctl, int32_t pid, const struct stat& st);

// Preserve one view of the shared memory directory across a scan.
struct SessionHost {
    SessionHost();
    bool describe(const std::string& path, const SessionFile& f, const struct stat& identity, SessionEntry& e) const;
    struct stat shm{};
    bool have_shm = false;
};

struct StreamHost {
    explicit StreamHost(std::string hostname);
    std::string name;
    uint64_t net_ns = 0;
    bool accepts(uint64_t version, const std::string& boot, uint64_t network) const;
    bool candidate(int directory, const std::string& name, bool& temporary) const;
};

// Keep the open record alive until the last identity check and optional removal.
class StreamRecord {
public:
    StreamRecord(int directory, const std::string& name, int flags);
    ~StreamRecord();
    StreamRecord(const StreamRecord&) = delete;
    StreamRecord& operator=(const StreamRecord&) = delete;
    int get() const;
    bool live(int directory, const std::string& name, const struct stat& st, bool temporary,
              int32_t pid, uint64_t start_ms) const;

private:
    struct Handle;
    std::unique_ptr<Handle> handle_;
};

}  // namespace caliper_live
