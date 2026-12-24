// The checks of stream_url.h. Each platform has them, also one without a network source.
#include "runtime/live/stream_url.h"

#include "caliper/live_net.h"
#include "protocol/net/hub.h"
#include "protocol/net/ws.h"

#include <algorithm>
#include <cctype>
#include <istream>

namespace caliper_live {
namespace {

bool valid_session_id(const std::string& s) {
    if (s.empty() || s.size() > CALIPER_NET_SESSION_ID_MAX) return false;
    for (unsigned char c : s)
        if (!(std::isalnum(c) || c == '.' || c == '_' || c == '-') || c >= 0x80) return false;
    return true;
}

}  // namespace

bool parse_stream_url(const std::string& in, StreamUrl* out, std::string* err) {
    std::string url = in;
    while (!url.empty() && (url.back() == ' ' || url.back() == '\n' || url.back() == '\r' || url.back() == '\t'))
        url.pop_back();
    while (!url.empty() && (url.front() == ' ' || url.front() == '\t')) url.erase(0, 1);
    std::string lower = url;
    for (char& c : lower) c = (char)std::tolower((unsigned char)c);
    bool page = false;
    if (lower.rfind("http://", 0) == 0) {
        url = "ws://" + url.substr(7);   // the page link: same host, port and token
        page = true;
    } else if (lower.rfind("https://", 0) == 0 || lower.rfind("wss://", 0) == 0) {
        *err = "the stream has no TLS: use the ws:// or http:// link on 127.0.0.1";
        return false;
    }
    caliper_net::WsUrl u;
    if (!caliper_net::parse_ws_url(url, &u, err)) return false;
    if (u.host != "127.0.0.1" && u.host != "localhost") {
        *err = "the stream is loopback only (127.0.0.1 or localhost), not " + u.host;
        return false;
    }
    if (!page && u.path != CALIPER_NET_PATH) {
        *err = "the stream path is " CALIPER_NET_PATH ", not " + u.path;
        return false;
    }
    caliper_net::HttpRequest q;
    q.query = u.query;
    StreamUrl s;
    if (!q.query_param(CALIPER_NET_TOKEN_PARAM, &s.token)) {
        *err = "the link has no token (…?token=<session token>)";
        return false;
    }
    if (!caliper_net::valid_token(s.token)) {
        *err = "the token must be 22 to 128 characters of A-Z, a-z, 0-9, _ and -";
        return false;
    }
    if (q.query_param("session", &s.session) && !valid_session_id(s.session)) {
        *err = "session must be 1 to 63 characters of A-Z, a-z, 0-9, ., _ and -";
        return false;
    }
    s.host = u.host;
    s.port = u.port;
    s.display = "ws://" + u.host + ":" + std::to_string(u.port) + CALIPER_NET_PATH;
    s.ws_url = s.display + "?" CALIPER_NET_TOKEN_PARAM "=" + s.token;
    *out = s;
    return true;
}

bool read_stream_url(std::istream& in, bool terminal, std::string* url, std::string* err) {
    if (terminal) {
        *err = "--url - needs a pipe or redirected stdin";
        return false;
    }
    std::string line;
    std::getline(in, line);
    const auto first = line.find_first_not_of(" \t");
    const auto last = line.find_last_not_of(" \t\r");
    StreamUrl link;
    std::string quoted;   // the parser can quote parts of the input
    if (last == std::string::npos || first > last ||
        std::any_of(line.begin() + first, line.begin() + last + 1, [](unsigned char c) { return c < ' ' || c > '~'; }) ||
        !parse_stream_url(line, &link, &quoted)) {
        *err = "--url - needs a valid stream link on stdin";
        return false;
    }
    *url = link.ws_url;
    if (!link.session.empty()) *url += "&session=" + link.session;
    return true;
}

}  // namespace caliper_live
