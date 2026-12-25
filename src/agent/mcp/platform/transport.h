#pragma once

#include "agent/mcp/loopback_http.h"

namespace caliper_builder::mcp::transport {
// The caller validates the loopback host and request before the transport touches a socket.
HttpResponse exchange(int port, const HttpRequest& request, const HttpLimits& limits,
                      const std::atomic<bool>* cancel, int* retained, const std::atomic<bool>* closing);
bool parse_head(const std::string& head, const HttpLimits& limits, HttpResponse* out, std::string* why);
long long content_length(const HttpResponse& response);
}
