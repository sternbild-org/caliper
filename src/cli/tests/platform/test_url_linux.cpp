#include "stdin_link.h"

void StdinLink::check_attachment() const {
    const char* unsupported = "attaching to a stream from stdin requires macOS";
    check({"--url", "-"}, link + "\n", 1, unsupported, true);
    check({"--url=-"}, "", 1, unsupported);
    // The writer stays open without a line or EOF until the child exits.
    check({"dev", path.string(), "--url=-"}, "", 1, unsupported, true);
}
