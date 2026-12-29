// live_reader_control.h: the session as one viewer sees it.
//
// ReaderControl owns the identity of the session and its producer, the admission of the viewer,
// the mode of its reads and its heartbeat. Of the viewer, only this class writes a word of the
// control. The reader thread makes each call: the frame thread in the embed core, or the thread
// of the caller in a standalone reader.
#pragma once

#include "caliper/live.h"
#include "compute/device/device_adapter.h"
#include "compute/live/live_shm.h"
#include "compute/live/live_socket.h"

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace caliper_live {

inline std::string cstr(const char* p, size_t cap) { return std::string(p, strnlen(p, cap)); }

// The admission of this viewer: its connection and the control mapping. The source
// shares it with the claim of each pending stream read. The connection thus ends only
// after the source and the last such claim have gone, and each claim clears its word
// before it drops its reference. The producer frees all claims at the end of the
// connection, so it must not end while a kernel still reads a claimed slot. A fork child
// has the object but not the connection (ProcessFd), and then neither the child nor its
// claims write a viewer word.
struct Admission {
    std::unique_ptr<SessionConnection> connection;
    std::shared_ptr<void> control;
    bool held() const { return connection->held(); }
};

class ReaderControl {
public:
    // `streams`: the adapter of a source that supplies each snapshot through read_slot().
    // Null for a source that supplies them through take().
    ReaderControl(std::unique_ptr<SessionConnection> connection, std::shared_ptr<void> control,
                  caliper::device::DeviceAdapter* streams);

    const std::string& session() const { return session_; }
    const std::string& script() const { return script_; }
    uint64_t start_unix_ms() const { return start_ms_; }
    int32_t producer_pid() const { return pid_; }

    // The viewer words of the session belong to the source that has the connection.
    // A fork child has the object but not the connection.
    bool admitted() const { return admission_->held(); }
    // A claim keeps the admission past the end of its source.
    const std::shared_ptr<Admission>& admission() const { return admission_; }
    SessionConnection& connection() { return *admission_->connection; }
    bool ended() const { return admission_->connection->ended(); }
    bool closed() const;

    bool stream_reads() const { return streams_ != nullptr; }
    caliper::device::DeviceAdapter* streams() const { return streams_; }

    void heartbeat();
    // Stop the heartbeat at once. Only an admitted viewer calls this.
    void detach();

    // Seqlock read of the table: equal, even generations around the copy. False when the
    // table is the one of *seen and when it is torn. The next call reads a torn table again.
    bool read_table(uint64_t* seen, std::vector<StreamEntry>* table) const;

private:
    std::shared_ptr<Admission> admission_;   // shared with pending stream reads
    CaliperLiveControl* ctl_;
    caliper::device::DeviceAdapter* streams_;
    std::string session_;
    std::string script_;
    int32_t     pid_ = 0;
    uint64_t    start_ms_ = 0;
};

}  // namespace caliper_live
