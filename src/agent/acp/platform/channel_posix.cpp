#include <agent/acp/jsonrpc.h>

#include "protocol/caliper_codes.gen.h"
#include "core/platform/fd_io.h"

#include <unistd.h>

namespace caliper_builder::acp {
namespace {
class FdChannel final : public ByteChannel {
public:
    FdChannel(int read_fd, int write_fd) : r_(read_fd), w_(write_fd) {}
    ~FdChannel() override {
        if (r_ >= 0) ::close(r_);
        if (w_ >= 0) ::close(w_);
    }
    IoStatus read(char* buffer, std::size_t capacity, std::size_t* got, int timeout_ms) override {
        return detail::read_fd(r_, buffer, capacity, got, timeout_ms);
    }
    IoStatus write(const char* data, std::size_t size, std::size_t* written, int timeout_ms) override {
        return detail::write_fd(w_, data, size, written, timeout_ms);
    }
    void close_write() override {
        if (w_ >= 0) ::close(w_);
        w_ = -1;
    }

private:
    int r_;
    int w_;
};

}  // namespace

ChannelPair make_pipe_channel_pair() {
    ChannelPair pair;
    int ab[2] = {-1, -1};
    int ba[2] = {-1, -1};
    if (!detail::make_pipe(ab) || !detail::make_pipe(ba)) {
        for (int fd : {ab[0], ab[1], ba[0], ba[1]})
            if (fd >= 0) ::close(fd);
        pair.error = {caliper_codes::kProcessSpawnFailed, "Could not create a pipe."};
        return pair;
    }
    for (int fd : {ab[0], ab[1], ba[0], ba[1]}) detail::set_nonblocking(fd);
    detail::set_nosigpipe(ab[1]);
    detail::set_nosigpipe(ba[1]);
    pair.a = std::make_unique<FdChannel>(ba[0], ab[1]);
    pair.b = std::make_unique<FdChannel>(ab[0], ba[1]);
    return pair;
}

}  // namespace caliper_builder::acp
