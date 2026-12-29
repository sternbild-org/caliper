#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include <sys/stat.h>

namespace caliper_live {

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
