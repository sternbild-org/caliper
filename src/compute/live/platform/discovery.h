#pragma once

#include "compute/live/live_shm.h"

#include <memory>
#include <string>

namespace caliper_live {

// True while the producer of a version 2 record runs. That version has no token file, and
// its record names the segments that its own viewer removes. This version thus never
// changes such a record.
bool version_2_runs(const std::string& path, const SessionFile& record);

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
