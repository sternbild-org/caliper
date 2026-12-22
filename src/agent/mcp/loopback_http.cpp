// The loopback HTTP/1.1 client (loopback_http.h).
#include <agent/mcp/loopback_http.h>

#include "protocol/caliper_codes.gen.h"
#include "core/jobs/progress_watchdog.h"

#include <algorithm>
#include <cstdint>
#include <cstring>

#include "agent/mcp/platform/transport.h"

namespace caliper_builder::mcp {

HttpConnection::~HttpConnection() { close(); }

int default_mcp_silence_ms() {
    return caliper_host::clamp_silence_int_ms(caliper_host::mcp_silence_ms());
}

std::string HttpResponse::header(const std::string& lower_name) const {
    for (const auto& h : headers)
        if (h.name == lower_name) return h.value;
    return {};
}

namespace {

bool is_tchar(char c) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return true;
    return std::strchr("!#$%&'*+-.^_`|~", c) != nullptr && c != '\0';
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

// A header value may hold visible ASCII, space, tab and bytes from 0x80.
bool value_ok(const std::string& v) {
    for (unsigned char c : v)
        if ((c < 0x20 && c != '\t') || c == 0x7f) return false;
    return true;
}

Error check_request(const std::string& host, int port, const HttpRequest& r) {
    if (host != "127.0.0.1")
        return {caliper_codes::kHttpRefusedHost, "This client connects only to 127.0.0.1.", "host"};
    if (port < 1 || port > 65535) return {caliper_codes::kHttpBadRequest, "The port is not between 1 and 65535.", "port"};
    if (r.method.empty() || r.method.size() > 16) return {caliper_codes::kHttpBadRequest, "The method is not a token.", "method"};
    for (char c : r.method)
        if (c < 'A' || c > 'Z') return {caliper_codes::kHttpBadRequest, "The method is not an upper-case token.", "method"};
    if (r.target.empty() || r.target[0] != '/' || r.target.size() > 8192)
        return {caliper_codes::kHttpBadRequest, "The target must start with '/' and have at most 8192 characters.", "target"};
    for (unsigned char c : r.target)
        if (c <= 0x20 || c >= 0x7f) return {caliper_codes::kHttpBadRequest, "The target holds a character that is not visible ASCII.", "target"};
    for (const auto& h : r.headers) {
        if (h.name.empty() || h.name.size() > 256) return {caliper_codes::kHttpBadRequest, "A header name is empty or too long.", "headers"};
        for (char c : h.name)
            if (!is_tchar(c)) return {caliper_codes::kHttpBadRequest, "A header name is not a token.", "headers"};
        const std::string n = lower(h.name);
        if (n == "host" || n == "connection" || n == "content-length" || n == "transfer-encoding")
            return {caliper_codes::kHttpBadRequest, "The client sets Host, Connection and Content-Length itself.", "headers"};
        // The value is never quoted in a message: it may be a token.
        if (!value_ok(h.value) || h.value.size() > 8192)
            return {caliper_codes::kHttpBadRequest, "A header value holds a control character or is too long.", "headers"};
    }
    return {};
}

}  // namespace

namespace transport {
bool parse_head(const std::string& head, const HttpLimits& limits, HttpResponse* out, std::string* why) {
    std::size_t pos = head.find("\r\n");
    const std::string status_line = head.substr(0, pos);
    if (status_line.size() < 12 || (status_line.compare(0, 9, "HTTP/1.1 ") != 0 && status_line.compare(0, 9, "HTTP/1.0 ") != 0)) {
        *why = "the status line is not HTTP/1.x";
        return false;
    }
    for (int i = 9; i < 12; ++i)
        if (status_line[i] < '0' || status_line[i] > '9') {
            *why = "the status code is not three digits";
            return false;
        }
    if (status_line.size() > 12 && status_line[12] != ' ') {
        *why = "the status code is not followed by a space";
        return false;
    }
    out->status = std::stoi(status_line.substr(9, 3));
    out->reason = status_line.size() > 13 ? status_line.substr(13) : std::string();
    if (!value_ok(out->reason)) {
        *why = "the reason phrase holds a control character";
        return false;
    }
    while (pos != std::string::npos) {
        const std::size_t start = pos + 2;
        pos = head.find("\r\n", start);
        const std::string line = head.substr(start, pos == std::string::npos ? std::string::npos : pos - start);
        if (line.empty()) {
            *why = "an empty line inside the head";
            return false;
        }
        if (line[0] == ' ' || line[0] == '\t') {
            *why = "a folded header line";
            return false;
        }
        const std::size_t colon = line.find(':');
        if (colon == std::string::npos || colon == 0) {
            *why = "a header line without a name";
            return false;
        }
        HttpHeader h;
        h.name = line.substr(0, colon);
        for (char c : h.name)
            if (!is_tchar(c)) {
                *why = "a header name that is not a token";
                return false;
            }
        h.name = lower(h.name);
        std::size_t a = colon + 1, b = line.size();
        while (a < b && (line[a] == ' ' || line[a] == '\t')) ++a;
        while (b > a && (line[b - 1] == ' ' || line[b - 1] == '\t')) --b;
        h.value = line.substr(a, b - a);
        if (!value_ok(h.value)) {
            *why = "a header value holds a control character";
            return false;
        }
        if (out->headers.size() >= limits.max_header_count) {
            *why = "more than " + std::to_string(limits.max_header_count) + " header fields";
            return false;
        }
        out->headers.push_back(std::move(h));
    }
    return true;
}

// The declared body length: -1 when there is none, -2 when it is malformed.
long long content_length(const HttpResponse& r) {
    long long found = -1;
    for (const auto& h : r.headers) {
        if (h.name != "content-length") continue;
        if (h.value.empty() || h.value.size() > 18) return -2;
        long long v = 0;
        for (char c : h.value) {
            if (c < '0' || c > '9') return -2;
            v = v * 10 + (c - '0');
        }
        if (found >= 0 && found != v) return -2;
        found = v;
    }
    return found;
}

}  // namespace

HttpResponse loopback_http_request(const std::string& host, int port, const HttpRequest& request,
                                   const HttpLimits& limits, const std::atomic<bool>* cancel, HttpConnection* hold,
                                   const std::atomic<bool>* closing) {
    HttpResponse out;
    out.error = check_request(host, port, request);
    if (out.error) return out;
    return transport::exchange(port, request, limits, cancel, hold ? &hold->fd_ : nullptr, closing);
}

}  // namespace caliper_builder::mcp
