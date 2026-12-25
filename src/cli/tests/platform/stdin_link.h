#pragma once

#include "support/platform/test_proc_posix.h"
#include <doctest/doctest.h>
#include <filesystem>

struct StdinLink {
    const char* exe;
    std::filesystem::path path;
    std::string data;
    const std::string marker = "private_link_fixture_0123456789";
    const std::string link = "http://127.0.0.1:8765/?token=" + marker;

    void check(const std::vector<std::string>& args, const std::string& input,
               int code, const char* message, bool keep_input_open = false) const {
        Proc p;
        REQUIRE(p.start(exe, args, {"CALIPER_DATA_DIR=" + data, "CALIPER_HIDDEN=1",
                                   "CALIPER_TEST_RENDERER_FAIL=1"}, input, keep_input_open));
        REQUIRE_MESSAGE(p.wait() == code, p.text);
        CHECK_MESSAGE(p.text.find(message) != std::string::npos, p.text);
        CHECK(p.text.find(marker) == std::string::npos);
        CHECK(p.text.find("=== ") == std::string::npos);
        CHECK_FALSE(std::filesystem::exists(data));
        if (keep_input_open && !input.empty()) {
            // A complete line must still be in the pipe after the child exits.
            REQUIRE(::fcntl(p.input_reader, F_SETFL, O_NONBLOCK) == 0);
            std::string unread(input.size(), '\0');
            CHECK(::read(p.input_reader, unread.data(), unread.size()) == static_cast<ssize_t>(input.size()));
        }
    }

    void check_attachment() const;
};
