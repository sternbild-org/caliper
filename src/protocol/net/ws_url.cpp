// The WebSocket URL helpers parse addresses and convert percent escapes without socket access.
#include "protocol/net/ws_url.h"
#include "protocol/net/ws.h"
#include "protocol/net/ws_handshake.h"

#include <algorithm>
#include <cctype>

namespace caliper_net {
using ws_handshake::lower;

bool HttpRequest::query_param(const std::string& name, std::string* value) const {
    size_t i = 0;
    while (i <= query.size()) {
        size_t j = query.find('&', i);
        if (j == std::string::npos) j = query.size();
        const std::string part = query.substr(i, j - i);
        const size_t eq = part.find('=');
        std::string k, v;
        if (url_decode(part.substr(0, eq), &k) && k == name) {
            if (eq == std::string::npos) v.clear();
            else if (!url_decode(part.substr(eq + 1), &v)) return false;
            *value = v;
            return true;
        }
        i = j + 1;
    }
    return false;
}

bool url_decode(const std::string& in, std::string* out) {
    out->clear();
    for (size_t i = 0; i < in.size(); ++i) {
        const char c = in[i];
        if (c == '+') {
            out->push_back(' ');
        } else if (c == '%') {
            if (i + 2 >= in.size() || !std::isxdigit((unsigned char)in[i + 1]) ||
                !std::isxdigit((unsigned char)in[i + 2]))
                return false;
            out->push_back((char)std::stoi(in.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            out->push_back(c);
        }
    }
    return true;
}

std::string file_name_encode(const std::string& in) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : in) {
        if (std::islower(c) || std::isdigit(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back((char)c);
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 15]);
        }
    }
    return out;
}

// A URL as an error may show it: without its query and fragment, since a
// stream link carries the session token in its query.
static std::string shown_url(const std::string& url) { return url.substr(0, url.find_first_of("?#")); }

bool parse_ws_url(const std::string& url, WsUrl* out, std::string* err) {
    const std::string scheme = "ws://";
    if (lower(url.substr(0, scheme.size())) != scheme) {
        *err = "not a ws:// URL: " + shown_url(url);
        return false;
    }
    std::string rest = url.substr(scheme.size());
    const size_t frag = rest.find('#');
    if (frag != std::string::npos) rest.resize(frag);
    const size_t slash = rest.find_first_of("/?");
    const std::string authority = rest.substr(0, slash);
    std::string target = slash == std::string::npos ? "/" : rest.substr(slash);
    if (target[0] == '?') target = "/" + target;
    if (authority.empty() || authority.find('@') != std::string::npos) {
        *err = "no host in " + shown_url(url);
        return false;
    }
    WsUrl u;
    const size_t colon = authority.rfind(':');
    if (authority[0] == '[') {
        *err = "IPv6 hosts are not supported: " + shown_url(url);
        return false;
    }
    if (colon == std::string::npos) {
        u.host = authority;
        u.port = 80;
    } else {
        u.host = authority.substr(0, colon);
        const std::string p = authority.substr(colon + 1);
        if (p.empty() || p.size() > 5 || !std::all_of(p.begin(), p.end(), ::isdigit) ||
            std::stoul(p) == 0 || std::stoul(p) > 65535) {
            *err = "bad port in " + shown_url(url);
            return false;
        }
        u.port = (uint16_t)std::stoul(p);
    }
    if (u.host.empty()) {
        *err = "no host in " + shown_url(url);
        return false;
    }
    u.host = lower(u.host);
    u.target = target;
    const size_t q = target.find('?');
    u.path = target.substr(0, q);
    u.query = q == std::string::npos ? std::string() : target.substr(q + 1);
    *out = u;
    return true;
}

}  // namespace caliper_net
