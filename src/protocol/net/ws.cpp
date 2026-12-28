// The clock of the WebSocket layer. Each endpoint has its own source file.
#include "protocol/net/ws.h"

#include <chrono>

namespace caliper_net {

uint64_t monotonic_ms() {
    using namespace std::chrono;
    return (uint64_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

}  // namespace caliper_net
