#include "local_shm.h"
#include <stdexcept>

namespace caliper::detail {
// A host-only client has no stream allocator. The caller prepares a CPU
// snapshot, and an unnamed default view does not select a local source.
bool LocalShmClient::implicit_source(const OfferDesc&, const std::string&) { return false; }
bool LocalShmClient::stream_ready(Device) const { return false; }
StreamTicket LocalShmClient::reserve(const std::string&, const StreamPlan&, Device, uint64_t, uint64_t) { return {}; }
void LocalShmClient::set_view_epoch(const std::string&, uint64_t) {}

StreamTicket::StreamTicket(StreamTicket&&) noexcept = default;
StreamTicket& StreamTicket::operator=(StreamTicket&&) noexcept = default;
StreamTicket::~StreamTicket() = default;
void StreamTicket::write(std::unique_ptr<StreamWrite>, TensorView&, TensorView*) {
    throw std::logic_error("A stream write needs a reserved device slot.");
}
}
