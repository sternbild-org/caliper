#include "agent/mcp/platform/transport.h"
#include "protocol/caliper_codes.gen.h"

namespace caliper_builder::mcp {

void HttpConnection::close() {
    fd_ = -1;
}

HttpResponse transport::exchange(int, const HttpRequest&, const HttpLimits&,
                                 const std::atomic<bool>*, int*, const std::atomic<bool>*) {
    HttpResponse out;
    out.error = {caliper_codes::kHttpUnsupported, "The loopback HTTP client is not available on Windows yet.", ""};
    return out;
}

}  // namespace caliper_builder::mcp
