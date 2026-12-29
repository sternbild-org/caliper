// The WebSocket URL helpers parse addresses and convert percent escapes without socket access.
#pragma once

#include <cstdint>
#include <string>

namespace caliper_net {

// Percent-decodes a query component ('+' becomes a space). False on a bad escape.
bool url_decode(const std::string& in, std::string* out);
// Percent-encodes a name (RFC 3986) for use as a file name. Only a to z, the digits, '-', '.', '_' and '~' stay. Thus a
// name is one file in its folder, two names never share a file on a disk that ignores case, and url_decode() of the
// result gives the name back.
std::string file_name_encode(const std::string& in);

// A parsed ws:// URL. host is as written ("127.0.0.1", "localhost"); port is
// 80 when the URL names none; target is the path plus "?query" ("/" when the
// URL has no path).
struct WsUrl {
    std::string host;
    uint16_t port = 80;
    std::string path;
    std::string query;
    std::string target;
};
bool parse_ws_url(const std::string& url, WsUrl* out, std::string* err);

}  // namespace caliper_net
