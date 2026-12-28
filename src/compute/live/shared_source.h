// shared_source.h: the viewer's end of a shared-memory session as a Source.
//
// The viewer connects to the socket of a session (live_socket.h) and maps each segment
// that the producer sends. The open connection is its claim, and its end says that the
// producer has gone. The adapter retains the published pages through the final draw.
// Only the reader thread changes a claim. An invalid layout cannot supply a snapshot.
//
// ShmSource owns the last table of the views, their mappings and the device handle of the
// viewer. It borrows the adapter of the segments. The reader thread makes each call and
// destroys the source.
#pragma once

#include "caliper/live.h"
#include "compute/device/device_adapter.h"
#include "compute/live/live_reader_control.h"
#include "compute/live/live_socket.h"
#include "compute/live/live_source.h"
#include "compute/live/live_view_mapping.h"

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace caliper_live {

class ShmSource : public Source {
public:
    // `streams`: see ReaderControl. `adapter` maps the segments of the views.
    ShmSource(std::unique_ptr<SessionConnection> connection, std::shared_ptr<void> control,
              caliper::device::DeviceAdapter& adapter, std::shared_ptr<void> device,
              caliper::device::DeviceAdapter* streams);

    ~ShmSource() override;

    std::string label() const override { return control_.session(); }
    std::string script() const override { return control_.script(); }
    uint64_t start_unix_ms() const override { return control_.start_unix_ms(); }
    int32_t producer_pid() const override { return control_.producer_pid(); }

    bool producer_alive() override;
    // The producer stores the mark before it ends the connection.
    bool producer_lost() override { return control_.ended() && !control_.closed(); }

    void heartbeat() override { control_.heartbeat(); }

    bool sync(std::vector<SourceView>* views) override;

    std::string view_failure() override { return std::exchange(view_failure_, {}); }

    bool take(uint64_t key, uint64_t after_seq, Snapshot* out) override;

    void release_prev(uint64_t key) override;

    void unclaim(uint64_t key) override;

    void drew(uint64_t key, uint64_t seq, uint64_t skipped) override;

    uint64_t producer_dropped(uint64_t key) override;

protected:
    ViewMapping* find(uint64_t key);

    ReaderControl control_;   // goes last, so each mapping goes before the connection

private:
    // One view of the table. Its segment arrives after the request for it.
    struct Row {
        StreamEntry entry;
        bool asked = false;
    };

    void read_table();
    // Map each segment that has arrived. A view that left the table needs none.
    void receive();

    caliper::device::DeviceAdapter& adapter_;
    std::shared_ptr<void> device_;
    uint64_t gen_seen_ = UINT64_MAX;
    std::vector<Row> rows_;          // the last table
    std::vector<ViewMapping> maps_;  // the views of it that have arrived
    bool changed_ = false;           // rows_ or maps_ changed since the last sync()
    std::string view_failure_;
};

// Map the control segment of an admitted connection, and check it before its first use.
// Null with *error on failure.
std::shared_ptr<void> map_control(SessionConnection& connection, std::string* error);

}  // namespace caliper_live
