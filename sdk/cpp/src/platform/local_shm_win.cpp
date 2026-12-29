#include "local_shm.h"

#include <stdexcept>

namespace caliper::detail {

struct LocalShmClient::Impl {};

LocalShmClient::LocalShmClient() : impl_(std::make_unique<Impl>()) {}
LocalShmClient::~LocalShmClient() = default;

void LocalShmClient::open(const LocalOptions&) {
    throw std::runtime_error("local shared-memory transport is supported on macOS and Linux");
}
void LocalShmClient::close() {}
bool LocalShmClient::is_open() const { return false; }
std::string LocalShmClient::session() const { return {}; }
std::string LocalShmClient::session_file() const { return {}; }
std::string LocalShmClient::data_dir() const { return {}; }
bool LocalShmClient::attached() const { return false; }
bool LocalShmClient::publish_snapshot(const std::string&, const PreparedSnapshot&, uint64_t) { return false; }
bool LocalShmClient::append_series(const std::string&, const float*, size_t, uint64_t, bool,
                                   std::optional<int64_t>) { return false; }
void LocalShmClient::remove_view(const std::string&) {}
bool LocalShmClient::publish_audio_snapshot(const std::string&, const PreparedSnapshot&, uint64_t, uint32_t) {
    return false;
}

// This client has no stream allocator. The caller prepares a CPU snapshot, and an
// unnamed default view does not select a local source.
bool LocalShmClient::implicit_source(const OfferDesc&, const std::string&) { return false; }
bool LocalShmClient::stream_ready(Device) const { return false; }
void LocalShmClient::permit_captures(Device) {}
StreamTicket LocalShmClient::reserve(const std::string&, const StreamPlan&, Device, uint64_t, uint64_t) { return {}; }
void LocalShmClient::set_view_epoch(const std::string&, uint64_t) {}

StreamTicket::StreamTicket(StreamTicket&&) noexcept = default;
StreamTicket& StreamTicket::operator=(StreamTicket&&) noexcept = default;
StreamTicket::~StreamTicket() = default;
void StreamTicket::write(std::unique_ptr<StreamWrite>, TensorView&, TensorView*) {
    throw std::logic_error("A stream write needs a reserved device slot.");
}

}  // namespace caliper::detail
