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
bool LocalShmClient::attached() const { return false; }
bool LocalShmClient::publish_snapshot(const std::string&, const PreparedSnapshot&, uint64_t) { return false; }
bool LocalShmClient::append_series(const std::string&, const float*, size_t, uint64_t, bool) { return false; }
void LocalShmClient::remove_view(const std::string&) {}
bool LocalShmClient::publish_audio_snapshot(const std::string&, const PreparedSnapshot&, uint64_t, uint32_t) {
    return false;
}

}  // namespace caliper::detail
