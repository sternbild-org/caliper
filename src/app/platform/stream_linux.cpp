#include "app/platform/desktop.h"
#include <cstdio>

namespace caliper_host {
int read_stream_link(std::string&) {
    // Refuse before a read because the pipe may still have a writer.
    std::fputs("caliper: attaching to a stream from stdin requires macOS\n", stderr);
    return 1;
}
}
