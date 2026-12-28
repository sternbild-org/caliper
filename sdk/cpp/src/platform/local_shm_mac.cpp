#include "local_shm.h"

namespace caliper::detail {
// An unnamed default view does not select a local source.
bool LocalShmClient::implicit_source(const OfferDesc&, const std::string&) { return false; }
}
