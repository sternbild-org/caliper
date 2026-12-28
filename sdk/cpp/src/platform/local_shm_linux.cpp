#include "local_shm.h"

namespace caliper::detail {
// A request without a source on the local stream selects the first offer.
bool LocalShmClient::implicit_source(const OfferDesc& offer, const std::string& source) {
    return !offer.sources.empty() && offer.sources.front().name == source;
}
}
