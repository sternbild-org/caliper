#pragma once
// stream_url.h: the link of a stream, as text and from the standard input of Caliper App and
// Caliper Viewer.

#include <cstdint>
#include <iosfwd>
#include <string>

namespace caliper_live {

// A stream URL, checked and normalised. Accepted forms:
//   ws://127.0.0.1:<port>/v3/stream?token=<token>     what a viewer connects to
//   http://127.0.0.1:<port>/?token=<token>            the page link caliper.serve() prints
// with "localhost" for 127.0.0.1, and an optional `session=<id>` parameter that
// names the session to attach to. The host must be loopback and the token
// 22 to 128 characters of [A-Za-z0-9_-] (the protocol's rules).
struct StreamUrl {
    std::string host;        // "127.0.0.1" or "localhost"
    uint16_t    port = 0;
    std::string token;
    std::string session;     // "" = the server's default
    std::string ws_url;      // ws://<host>:<port>/v3/stream?token=<token>
    std::string display;     // ws://<host>:<port>/v3/stream (no token: safe to show and log)
};
bool parse_stream_url(const std::string& url, StreamUrl* out, std::string* err);

// `--url -`: one link from the first line of the standard input `in`, because each user of the
// computer can read the arguments of a process. `terminal`: `in` is a terminal, which shows what a
// person types. *url receives the ws:// link with its session. On a failure, *err is one of two
// fixed texts and never quotes the input.
bool read_stream_url(std::istream& in, bool terminal, std::string* url, std::string* err);

}  // namespace caliper_live
