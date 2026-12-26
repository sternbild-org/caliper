#include "stdin_link.h"

void StdinLink::check_attachment() const {
    const char* invalid = "--url - needs a valid stream link on stdin";
    check({"--url", "-"}, "", 2, invalid);
    check({"dev", path.string(), "--url=-"}, " \t\r\n", 2, invalid);
    check({"--url=-"}, link + '\0' + "\n", 2, invalid);
    check({"--url=-"}, marker, 2, invalid);
    check({"--url", "-"}, "ws://127.0.0.1:8765/" + marker + "?token=" + marker + "\n", 2, invalid);
    check({"--url", "-"}, link + "&session=bad/id\n", 2, invalid);

    // A valid session ID can contain the token. Stop before window creation or attachment.
    const auto check_valid = [&](const std::vector<std::string>& args, const std::string& session) {
        Proc p;
        REQUIRE(p.start(exe, args, {"CALIPER_DATA_DIR=" + data, "CALIPER_HIDDEN=1", "CALIPER_RENDERER=gl"},
                        link + "&session=" + session + "\n"));
        REQUIRE_MESSAGE(p.wait() == 1, p.text);
        CHECK_MESSAGE(p.text.find("CALIPER_RENDERER=gl") != std::string::npos, p.text);
        CHECK(p.text.find(invalid) == std::string::npos);
        CHECK(p.text.find(marker) == std::string::npos);
    };
    check_valid({"--url", "-"}, marker);
    check_valid({"dev", path.string(), "--url=-"}, "run." + marker + "-1");
}
