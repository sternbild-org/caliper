#include "local_shm.h"
#include <stdexcept>

namespace caliper::detail {
// A host-only client has no stream allocator. The caller prepares a CPU
// snapshot, and an unnamed default view does not select a local source.
bool LocalShmClient::implicit_source(const OfferDesc&, const std::string&) { return false; }
bool LocalShmClient::stream_ready(Device) const { return false; }
CudaTicket LocalShmClient::reserve(const std::string&, const CudaPlan&, Device, uint64_t, uint64_t) { return {}; }
void LocalShmClient::set_view_epoch(const std::string&, uint64_t) {}

CudaTicket::CudaTicket(CudaTicket&&) noexcept = default;
CudaTicket& CudaTicket::operator=(CudaTicket&&) noexcept = default;
CudaTicket::~CudaTicket() = default;
void CudaTicket::write(std::unique_ptr<CudaWrite>, TensorView&, TensorView*) {
    throw std::logic_error("A stream write needs a reserved device slot.");
}
}
