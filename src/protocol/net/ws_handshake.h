// The HTTP upgrade codec reads and writes the handshake for both WebSocket endpoints.
#pragma once

#include "protocol/net/ws.h"

namespace caliper_net::ws_handshake {

using Headers = std::vector<std::pair<std::string, std::string>>;

std::string lower(std::string s);
const char* status_text(int status);
std::string status_body(int status);   // the words of the status as the body of an answer
std::string client_key();
std::string upgrade_request(const WsUrl& url, const std::string& origin, const Headers& extra, const std::string& key);
std::string upgrade_response(const HttpRequest& request, const Headers& extra);
std::string http_response(const HttpRequest& request, int status, const std::string& type, const std::string& body,
                          const Headers& extra, bool hold);
bool parse_request(const std::string& head, HttpRequest& request);
size_t body_size(HttpRequest& request, const Options& options);

struct UpgradeResult {
    std::string error;
    int refusal_status = 0;
};

UpgradeResult check_response(const std::string& head, const std::string& key);

}  // namespace caliper_net::ws_handshake
