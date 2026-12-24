// A producer owns the control, the session file and the published views.
// Only the producer thread changes them. The file and mapping locks must
// outlive the last unlink. Calls return an empty string on success.
#pragma once

#include "compute/live/live_shm.h"
#include "compute/device/device_adapter.h"

namespace caliper_live {

using StreamEntry = CaliperLiveViewEntry;

struct NewShm {
    int fd = -1;
    caliper::device::DeviceAdapter* adapter;
    void* device = nullptr;
    void** native = nullptr;
    // The control table holds CPU data. Only views can own a native buffer.
    NewShm() : adapter(caliper::device::find(CALIPER_DEV_CPU)) {}
    NewShm(caliper::device::DeviceAdapter& storage, void* handle, void*& buffer)
        : adapter(&storage), device(handle), native(&buffer) {}
    NewShm(const NewShm&) = delete;
    NewShm& operator=(const NewShm&) = delete;
    ~NewShm() { if (fd >= 0) close(fd); }
    std::shared_ptr<void> create(const std::string& name, uint64_t len, int* error);
};

struct ViewName {
    const std::string& session;
    uint64_t& next_id;
    uint64_t id = 0;
    std::string name;

    bool next() {
        if (next_id > kMaxViewId) return false;
        id = next_id++;
        name = seg_name(session, id);
        return true;
    }

    void assign(CaliperLiveSegmentHeader& header, StreamEntry& row) const {
        header.view_id = row.view_id = id;
        std::snprintf(row.segment, sizeof row.segment, "%s", name.c_str());
    }
};

struct Publication {
    struct State;
    std::unique_ptr<State> state;

    Publication();
    ~Publication();
    bool owner(const CaliperLiveControl& ctl) const;
    std::string create_control(NewShm& shm, const std::string& session, const std::string& name,
                               uint64_t len, std::shared_ptr<void>& mapping);
    std::string publish_control(NewShm& shm, const std::string& session, const std::string& name);
    bool write_record(const std::string& dir, std::string& file, SessionFile& meta, std::string* why);
    void update_record(std::string& file, const SessionFile& meta);
    void remove_record(const std::string& file, const SessionFile& meta, bool complete);
    bool unlink_control(const std::string& name);
};

std::string create_view(NewShm& shm, ViewName& name, uint64_t len, std::shared_ptr<void>& mapping, struct stat& identity);
std::string publish_view(NewShm& shm, ViewName& name, CaliperLiveSegmentHeader& header, StreamEntry& row);
bool unlink_view_mapping(const std::string& name, const struct stat& identity);
bool token_suffix(uint32_t& suffix);
const char* program_name();

}  // namespace caliper_live
