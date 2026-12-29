// The HTTP upgrade codec reads and writes the handshake for both WebSocket endpoints.
#include "protocol/net/ws_handshake.h"

#include "protocol/net/sha1.h"

#include <cctype>
#include <cstdlib>
#include <random>

namespace caliper_net {

std::string HttpRequest::header(const std::string& lower_name) const {
    for (const auto& kv : headers)
        if (kv.first == lower_name) return kv.second;
    return {};
}

namespace ws_handshake {

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

const char* status_text(int status) {
    switch (status) {
        case 101: return "Switching Protocols";
        case 200: return "OK";
        case 204: return "No Content";
        case 301: return "Moved Permanently";
        case 302: return "Found";
        case 304: return "Not Modified";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 408: return "Request Timeout";
        case 426: return "Upgrade Required";
        case 429: return "Too Many Requests";
        case 431: return "Request Header Fields Too Large";
        case 500: return "Internal Server Error";
        case 503: return "Service Unavailable";
        default: return "Status";
    }
}

std::string status_body(int status) { return std::string(status_text(status)) + "\n"; }

namespace {

constexpr const char* kWsGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
    return s.substr(a, b - a);
}

// True when the comma-separated header value holds `token` (case-insensitive).
bool has_token(const std::string& value, const char* token) {
    size_t i = 0;
    const std::string want = lower(token);
    while (i <= value.size()) {
        size_t j = value.find(',', i);
        if (j == std::string::npos) j = value.size();
        if (lower(trim(value.substr(i, j - i))) == want) return true;
        i = j + 1;
    }
    return false;
}

std::string accept_key(const std::string& client_key) {
    const std::string s = client_key + kWsGuid;
    uint8_t d[20];
    sha1(s.data(), s.size(), d);
    return base64_encode(d, sizeof d);
}

// Splits an HTTP head (without the final CRLF CRLF) into its first line and
// lower-cased header fields. False on a malformed field or an obsolete folded
// line.
bool split_head(const std::string& head, std::string* first,
                std::vector<std::pair<std::string, std::string>>* fields) {
    size_t pos = head.find("\r\n");
    *first = head.substr(0, pos);
    while (pos != std::string::npos && pos + 2 <= head.size()) {
        const size_t start = pos + 2;
        if (start >= head.size()) break;
        size_t end = head.find("\r\n", start);
        if (end == std::string::npos) end = head.size();
        const std::string line = head.substr(start, end - start);
        if (line.empty()) break;
        if (line[0] == ' ' || line[0] == '\t') return false;   // obs-fold
        const size_t colon = line.find(':');
        if (colon == std::string::npos || colon == 0) return false;
        const std::string name = line.substr(0, colon);
        for (char c : name)
            if (c == ' ' || c == '\t') return false;
        fields->emplace_back(lower(name), trim(line.substr(colon + 1)));
        pos = end == head.size() ? std::string::npos : end;
    }
    return true;
}

std::string field(const std::vector<std::pair<std::string, std::string>>& f, const char* name) {
    for (const auto& kv : f)
        if (kv.first == name) return kv.second;
    return {};
}

bool has_field(const std::vector<std::pair<std::string, std::string>>& f, const char* name) {
    for (const auto& kv : f)
        if (kv.first == name) return true;
    return false;
}

void random_fill(uint8_t* p, size_t n) {
    std::random_device rd;
    for (size_t i = 0; i < n; i += 4) {
        const uint32_t v = rd();
        for (size_t j = 0; j < 4 && i + j < n; ++j) p[i + j] = uint8_t(v >> (8 * j));
    }
}

}  // namespace

std::string client_key() {
    uint8_t k[16];
    random_fill(k, sizeof k);
    return base64_encode(k, sizeof k);
}

std::string upgrade_request(const WsUrl& u, const std::string& origin, const Headers& extra, const std::string& key) {
    std::string host = u.host + ":" + std::to_string(u.port);
    for (const auto& kv : extra)
        if (lower(kv.first) == "host") host = kv.second;
    std::string r = "GET " + u.target + " HTTP/1.1\r\n";
    r += "Host: " + host + "\r\n";
    r += "Upgrade: websocket\r\nConnection: Upgrade\r\n";
    r += "Sec-WebSocket-Key: " + key + "\r\n";
    r += "Sec-WebSocket-Version: 13\r\n";
    if (!origin.empty()) r += "Origin: " + origin + "\r\n";
    for (const auto& kv : extra)
        if (lower(kv.first) != "host") r += kv.first + ": " + kv.second + "\r\n";
    r += "\r\n";
    return r;
}

std::string upgrade_response(const HttpRequest& req, const Headers& extra) {
    std::string r = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n";
    r += "Sec-WebSocket-Accept: " + accept_key(req.header("sec-websocket-key")) + "\r\n";
    for (const auto& kv : extra) r += kv.first + ": " + kv.second + "\r\n";
    r += "\r\n";
    return r;
}

std::string http_response(const HttpRequest& req, int status, const std::string& type, const std::string& body,
                          const Headers& extra, bool hold) {
    std::string r = "HTTP/1.1 " + std::to_string(status) + " " + status_text(status) + "\r\n";
    if (!type.empty()) r += "Content-Type: " + type + "\r\n";
    r += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    r += "Cache-Control: no-store\r\n";
    r += hold ? "Connection: keep-alive\r\n" : "Connection: close\r\n";
    for (const auto& kv : extra) r += kv.first + ": " + kv.second + "\r\n";
    r += "\r\n";
    if (req.method != "HEAD") r += body;
    return r;
}

bool parse_request(const std::string& head, HttpRequest& r) {
    std::string first;
    std::vector<std::pair<std::string, std::string>> f;
    if (!split_head(head, &first, &f)) {
        return false;
    }
    // METHOD SP request-target SP HTTP-version
    const size_t a = first.find(' ');
    const size_t b = a == std::string::npos ? a : first.find(' ', a + 1);
    if (a == std::string::npos || b == std::string::npos || first.find(' ', b + 1) != std::string::npos) {
        return false;
    }
    r.method = first.substr(0, a);
    r.target = first.substr(a + 1, b - a - 1);
    const std::string version = first.substr(b + 1);
    if (r.method.empty() || r.target.empty() || version.rfind("HTTP/1.", 0) != 0) {
        return false;
    }
    const size_t q = r.target.find('?');
    r.path = r.target.substr(0, q);
    r.query = q == std::string::npos ? std::string() : r.target.substr(q + 1);
    r.host = field(f, "host");
    r.has_origin = has_field(f, "origin");
    r.origin = field(f, "origin");
    std::string key_raw;
    r.websocket = r.method == "GET" && version == "HTTP/1.1" &&
                  has_token(field(f, "upgrade"), "websocket") &&
                  has_token(field(f, "connection"), "upgrade") &&
                  field(f, "sec-websocket-version") == "13" &&
                  base64_decode(field(f, "sec-websocket-key"), &key_raw) && key_raw.size() == 16;
    r.headers = std::move(f);
    return true;
}

size_t body_size(HttpRequest& req, const Options& opt) {
    // A body that the owner takes for this request (REQUEST BODIES, ws.h):
    // a Content-Length of digits only, within what body_limit allows.
    const std::string length = field(req.headers, "content-length");
    if (opt.body_limit && !length.empty() && length.size() <= 18 &&
        length.find_first_not_of("0123456789") == std::string::npos &&
        !has_field(req.headers, "transfer-encoding")) {
        const unsigned long long n = std::stoull(length);
        if (n > 0 && n <= (unsigned long long)opt.body_limit(req)) return (size_t)n;
    }
    return 0;
}

UpgradeResult check_response(const std::string& head, const std::string& key) {
    std::string first;
    std::vector<std::pair<std::string, std::string>> f;
    if (!split_head(head, &first, &f) || first.rfind("HTTP/1.1 ", 0) != 0 || first.size() < 12) {
        return {"malformed upgrade response"};
    }
    const int status = std::atoi(first.c_str() + 9);
    if (status != 101) {
        return {"the server refused the upgrade: " + first.substr(9), status};
    }
    if (!has_token(field(f, "upgrade"), "websocket") || !has_token(field(f, "connection"), "upgrade") ||
        field(f, "sec-websocket-accept") != accept_key(key)) {
        return {"bad upgrade response (Upgrade, Connection or Sec-WebSocket-Accept)"};
    }
    if (has_field(f, "sec-websocket-extensions") || has_field(f, "sec-websocket-protocol")) {
        return {"the server chose an extension or a subprotocol nobody offered"};
    }
    return {};
}

}  // namespace ws_handshake
}  // namespace caliper_net
