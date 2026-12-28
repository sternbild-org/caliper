// shared_source.h: the viewer's end of a shared-memory session as a Source.
//
// The viewer connects to the socket of a session (live_socket.h) and maps each segment
// that the producer sends. The open connection is its claim, and its end says that the
// producer has gone. The adapter retains the published pages through the final draw.
// Only the reader thread changes a claim. An invalid layout cannot supply a snapshot.
#pragma once

#include "caliper/live.h"
#include "caliper/live_net.h"
#include "compute/device/device_adapter.h"
#include "compute/live/live_reader_control.h"
#include "compute/live/live_shm.h"
#include "compute/live/live_socket.h"
#include "compute/live/live_source.h"
#include "compute/live/live_view_mapping.h"

#include <caliper/tensor.h>

#include <algorithm>
#include <cstring>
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
              caliper::device::DeviceAdapter* streams)
        : control_(std::move(connection), std::move(control), streams), adapter_(adapter),
          device_(std::move(device)) {}

    ~ShmSource() override {
        if (!control_.admitted()) return;
        // Give the producer every slot back and stop the heartbeat at once. The claims
        // of a stream source belong to its pending reads (claim_slot).
        if (!control_.stream_reads()) {
            for (auto& m : maps_) m.release_claims();
        }
        control_.detach();
    }

    std::string label() const override { return control_.session(); }
    std::string script() const override { return control_.script(); }
    uint64_t start_unix_ms() const override { return control_.start_unix_ms(); }
    int32_t producer_pid() const override { return control_.producer_pid(); }

    bool producer_alive() override {
        receive();
        return control_.admitted() && !control_.ended() && !control_.closed();
    }
    // The producer stores the mark before it ends the connection.
    bool producer_lost() override { return control_.ended() && !control_.closed(); }

    void heartbeat() override { control_.heartbeat(); }

    bool sync(std::vector<SourceView>* views) override {
        if (!control_.admitted()) return false;
        receive();
        read_table();
        for (auto& row : rows_) {
            if (row.asked || control_.connection().open_requests() == CALIPER_LIVE_MAX_VIEWS) continue;
            row.asked = true;
            control_.connection().request(row.entry.view_id);
        }
        if (!std::exchange(changed_, false)) return false;
        views->clear();
        for (const auto& row : rows_)
            if (const ViewMapping* m = find(row.entry.view_id)) views->push_back({m->key(), m->name(), m->kind()});
        return true;
    }

    std::string view_failure() override { return std::exchange(view_failure_, {}); }

    bool take(uint64_t key, uint64_t after_seq, Snapshot* out) override {
        ViewMapping* m = find(key);
        if (!m || !control_.admitted()) return false;
        // A stream source claims a snapshot slot only for a read (read_slot).
        if (control_.stream_reads() && !m->one_slot()) return false;
        return m->take(after_seq, out);
    }

    void release_prev(uint64_t key) override {
        ViewMapping* m = find(key);
        if (!m || !control_.admitted()) return;
        m->release_prev();
    }

    void unclaim(uint64_t key) override {
        if (control_.stream_reads()) return;   // each pending read releases its own claim
        ViewMapping* m = find(key);
        if (!m || !control_.admitted()) return;
        m->unclaim();
    }

    void drew(uint64_t key, uint64_t seq, uint64_t skipped) override {
        ViewMapping* m = find(key);
        if (!m || !control_.admitted()) return;
        m->drew(seq, skipped);
    }

    uint64_t producer_dropped(uint64_t key) override {
        ViewMapping* m = find(key);
        return m ? m->producer_dropped() : 0;
    }

protected:
    // One view of the table. Its segment arrives after the request for it.
    struct Row {
        StreamEntry entry;
        bool asked = false;
    };

    void read_table() {
        std::vector<StreamEntry> table;
        if (!control_.read_table(&gen_seen_, &table)) return;
        changed_ = true;
        std::vector<Row> rows;
        std::vector<ViewMapping> maps;
        for (auto& e : table) {
            if (e.state != CALIPER_LIVE_ENTRY_ACTIVE) continue;
            e.name[CALIPER_LIVE_NAME_MAX - 1] = '\0';
            const auto old = std::find_if(rows_.begin(), rows_.end(),
                                          [&](const Row& r) { return r.entry.view_id == e.view_id; });
            rows.push_back({e, old != rows_.end() && old->asked});
            if (ViewMapping* have = find(e.view_id)) maps.push_back(std::move(*have));
        }
        rows_ = std::move(rows);
        maps_ = std::move(maps);   // dropped entries release their mapping and buffer
    }

    // Map each segment that has arrived. A view that left the table needs none.
    void receive() {
        control_.connection().receive([&](uint64_t stream_id, int file, const std::string& reason) {
            const auto row = std::find_if(rows_.begin(), rows_.end(),
                                          [&](const Row& r) { return r.entry.view_id == stream_id; });
            if (row == rows_.end() || find(stream_id)) return;
            if (!reason.empty()) view_failure_ = std::string("view '") + row->entry.name + "': " + reason;
            ViewMapping m;
            if (file < 0 || !m.open(row->entry, file, control_.producer_pid(), adapter_, device_.get())) return;
            maps_.push_back(std::move(m));
            changed_ = true;
        });
    }

    ViewMapping* find(uint64_t key) {
        for (auto& m : maps_)
            if (m.key() == key) return &m;
        return nullptr;
    }

    ReaderControl control_;   // goes last, so each mapping goes before the connection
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
