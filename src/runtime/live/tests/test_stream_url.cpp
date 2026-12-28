// The checks of a stream link, and the link that comes from standard input.
#include "runtime/live/stream_url.h"

#include <doctest/doctest.h>

#include <sstream>
#include <string>

TEST_CASE("live/net: stream links are checked and normalised") {
    caliper_live::StreamUrl u;
    std::string err;
    const std::string tok = "abcdefghijklmnopqrstuv";
    REQUIRE(caliper_live::parse_stream_url("ws://127.0.0.1:8765/v3/stream?token=" + tok, &u, &err));
    CHECK(u.port == 8765);
    CHECK(u.token == tok);
    CHECK(u.session.empty());
    CHECK(u.ws_url == "ws://127.0.0.1:8765/v3/stream?token=" + tok);
    CHECK(u.display == "ws://127.0.0.1:8765/v3/stream");
    REQUIRE(caliper_live::parse_stream_url(" http://localhost:9/?token=" + tok + "&session=clp-1-a \n", &u, &err));
    CHECK(u.host == "localhost");
    CHECK(u.session == "clp-1-a");
    CHECK(u.ws_url == "ws://localhost:9/v3/stream?token=" + tok);
    CHECK_FALSE(caliper_live::parse_stream_url("ws://10.0.0.2:9/v3/stream?token=" + tok, &u, &err));
    CHECK(err.find("loopback") != std::string::npos);
    CHECK_FALSE(caliper_live::parse_stream_url("ws://127.0.0.1:9/v3/stream?token=short", &u, &err));
    CHECK_FALSE(caliper_live::parse_stream_url("ws://127.0.0.1:9/v3/stream", &u, &err));
    CHECK_FALSE(caliper_live::parse_stream_url("ws://127.0.0.1:9/other?token=" + tok, &u, &err));
    CHECK_FALSE(caliper_live::parse_stream_url("wss://127.0.0.1:9/v3/stream?token=" + tok, &u, &err));
    CHECK_FALSE(caliper_live::parse_stream_url("ws://127.0.0.1:9/v3/stream?token=" + tok + "&session=a/b", &u, &err));
    // No error repeats the token, whatever is wrong with the link.
    for (const std::string bad : {"ftp://127.0.0.1:9/v3/stream?token=", "ws:///v3/stream?token=",
                                  "ws://127.0.0.1:99999/v3/stream?token=", "http://127.0.0.1:0/?token=",
                                  "ws://[::1]:9/v3/stream?token=", "ws://10.0.0.2:9/v3/stream?token=",
                                  "ws://127.0.0.1:9/other?token=", "wss://127.0.0.1:9/v3/stream?token="}) {
        CAPTURE(bad);
        err.clear();
        CHECK_FALSE(caliper_live::parse_stream_url(bad + tok, &u, &err));
        CHECK_FALSE(err.empty());
        CHECK(err.find(tok) == std::string::npos);
    }
}

TEST_CASE("live/net: a link comes from the first line of standard input, and an error never quotes it") {
    const std::string tok = "abcdefghijklmnopqrstuv";
    const std::string link = "ws://127.0.0.1:9/v3/stream?token=" + tok;
    const auto read = [](const std::string& text, bool terminal, std::string* url, std::string* err) {
        std::istringstream in(text);
        return caliper_live::read_stream_url(in, terminal, url, err);
    };
    std::string url, err;
    REQUIRE(read("\t http://127.0.0.1:9/?token=" + tok + "&session=clp-1-a \r\nnext\n", false, &url, &err));
    CHECK(url == link + "&session=clp-1-a");
    REQUIRE(read(link, false, &url, &err));   // a file without a line end
    CHECK(url == link);
    CHECK_FALSE(read(link + "\n", true, &url, &err));
    CHECK(err == "--url - needs a pipe or redirected stdin");
    for (const std::string& bad : {std::string(), std::string(" \t\r\n"), "\n" + link, tok, link + '\0', link + "&session=a/b"}) {
        err.clear();
        CHECK_FALSE(read(bad, false, &url, &err));
        CHECK(err == "--url - needs a valid stream link on stdin");
    }
}
