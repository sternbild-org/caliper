#include "compute/live/shared_source.h"

#include <algorithm>

namespace caliper_live {

ShmSource::ShmSource(std::unique_ptr<SessionConnection> connection, std::shared_ptr<void> control,
                     caliper::device::DeviceAdapter& adapter, std::shared_ptr<void> device,
                     caliper::device::DeviceAdapter* streams)
    : control_(std::move(connection), std::move(control), streams), adapter_(adapter),
      device_(std::move(device)) {}

ShmSource::~ShmSource() {
    if (!control_.admitted()) return;
    // Give the producer every slot back and stop the heartbeat at once. The claims
    // of a stream source belong to its pending reads (claim_slot).
    if (!control_.stream_reads()) {
        for (auto& m : maps_) m.release_claims();
    }
    control_.detach();
}

bool ShmSource::producer_alive() {
    receive();
    return control_.admitted() && !control_.ended() && !control_.closed();
}

bool ShmSource::sync(std::vector<SourceView>* views) {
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

bool ShmSource::take(uint64_t key, uint64_t after_seq, Snapshot* out) {
    ViewMapping* m = find(key);
    if (!m || !control_.admitted()) return false;
    // A stream source claims a snapshot slot only for a read (read_slot).
    if (control_.stream_reads() && !m->one_slot()) return false;
    return m->take(after_seq, out);
}

void ShmSource::release_prev(uint64_t key) {
    ViewMapping* m = find(key);
    if (!m || !control_.admitted()) return;
    m->release_prev();
}

void ShmSource::unclaim(uint64_t key) {
    if (control_.stream_reads()) return;   // each pending read releases its own claim
    ViewMapping* m = find(key);
    if (!m || !control_.admitted()) return;
    m->unclaim();
}

void ShmSource::drew(uint64_t key, uint64_t seq, uint64_t skipped) {
    ViewMapping* m = find(key);
    if (!m || !control_.admitted()) return;
    m->drew(seq, skipped);
}

uint64_t ShmSource::producer_dropped(uint64_t key) {
    ViewMapping* m = find(key);
    return m ? m->producer_dropped() : 0;
}

void ShmSource::read_table() {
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

void ShmSource::receive() {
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

ViewMapping* ShmSource::find(uint64_t key) {
    for (auto& m : maps_)
        if (m.key() == key) return &m;
    return nullptr;
}

}  // namespace caliper_live
